//! Finding the mounted USB drives and SD cards, and disconnecting them.
//!
//! Filesystems carry the names macOS gives them ("msdos" = FAT32, "exfat", "hfs", "apfs") on
//! every platform, because the export's naming and size rules go by those names.

/// A mounted drive that can be used as a device.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Drive {
    pub root: String,
    pub name: String,
    pub fs: String,
}

#[cfg(not(target_os = "linux"))]
pub fn list() -> Vec<Drive> {
    let mut found = vec![];
    let mount = std::process::Command::new("/sbin/mount").output().map(|o| String::from_utf8_lossy(&o.stdout).to_string()).unwrap_or_default();
    for line in mount.lines() {
        // "/dev/disk4s1 on /Volumes/USB (msdos, local, nodev, nosuid, noowners)"
        let Some((_, rest)) = line.split_once(" on ") else { continue };
        let Some((mp, opts)) = rest.rsplit_once(" (") else { continue };
        if !mp.starts_with("/Volumes/") {
            continue;
        }
        let fs = opts.split(',').next().unwrap_or("").trim().to_string();
        if !matches!(fs.as_str(), "msdos" | "exfat" | "hfs" | "apfs") || opts.contains("read-only") {
            continue;
        }
        let name = mp.trim_start_matches("/Volumes/").to_string();
        let root = std::path::Path::new(mp);
        // Skip app installer images unless they already hold a device library.
        let installer = root.join("Applications").exists() || std::fs::read_dir(root).map(|d| d.flatten().any(|e| e.path().extension().map(|x| x == "app").unwrap_or(false))).unwrap_or(false);
        if name == "Recovery" || (installer && !root.join("PIONEER").exists()) {
            continue;
        }
        found.push(Drive { root: mp.to_string(), name, fs });
    }
    found
}

/// Unmounts the whole disk behind `root`, so that it can be pulled out.
#[cfg(not(target_os = "linux"))]
pub fn eject(root: &str) -> Result<(), String> {
    match std::process::Command::new("/usr/sbin/diskutil").arg("eject").arg(root).output() {
        Ok(o) if o.status.success() => Ok(()),
        Ok(o) => Err(String::from_utf8_lossy(&o.stderr).trim().to_string()),
        Err(e) => Err(e.to_string()),
    }
}

#[cfg(target_os = "linux")]
pub use linux::{eject, list};

#[cfg(target_os = "linux")]
mod linux {
    use super::Drive;
    use std::path::{Path, PathBuf};

    /// One line of /proc/self/mountinfo.
    #[derive(Clone, Debug, PartialEq, Eq)]
    struct Mount {
        /// "major:minor" of the block device.
        dev: String,
        point: String,
        fs: String,
        source: String,
        read_only: bool,
    }

    /// Undo the kernel's octal escapes (space, tab, newline and backslash).
    fn unescape(s: &str) -> Option<String> {
        let b = s.as_bytes();
        let mut out = Vec::with_capacity(b.len());
        let mut i = 0;
        while i < b.len() {
            let octal = b.get(i + 1..i + 4).filter(|d| b[i] == b'\\' && d[0] <= b'3' && d.iter().all(|c| (b'0'..=b'7').contains(c)));
            if let Some(d) = octal {
                out.push((d[0] - b'0') * 64 + (d[1] - b'0') * 8 + (d[2] - b'0'));
                i += 4;
            } else {
                out.push(b[i]);
                i += 1;
            }
        }
        String::from_utf8(out).ok()
    }

    /// "36 25 8:17 / /media/dj/MY\040USB rw,nosuid shared:1 - vfat /dev/sdb1 rw,uid=1000"
    fn parse_line(line: &str) -> Option<Mount> {
        let (left, right) = line.split_once(" - ")?;
        let l: Vec<&str> = left.split(' ').collect();
        let r: Vec<&str> = right.split(' ').collect();
        // The second set of options is the filesystem's own: a damaged FAT drive that the
        // kernel switched to read-only shows it only there.
        let read_only = [l.get(5)?, r.get(2)?].iter().any(|o| o.split(',').any(|x| x == "ro"));
        Some(Mount { dev: l.get(2)?.to_string(), point: unescape(l.get(4)?)?, fs: r.first()?.to_string(), source: unescape(r.get(1)?)?, read_only })
    }

    fn mounts() -> Vec<Mount> {
        // Read as bytes: one mount with a name that is not UTF-8 must not hide the others.
        let text = std::fs::read("/proc/self/mountinfo").unwrap_or_default();
        String::from_utf8_lossy(&text).lines().filter_map(parse_line).collect()
    }

    /// The name the export uses for a Linux filesystem; None if it can't be a device.
    fn mac_fs(fs: &str) -> Option<&'static str> {
        match fs {
            "vfat" | "msdos" => Some("msdos"),
            "exfat" => Some("exfat"),
            "hfsplus" => Some("hfs"),
            "apfs" => Some("apfs"),
            _ => None,
        }
    }

    /// The whole disk a partition is on, as its sysfs directory.
    fn disk_of(dev: &str) -> Option<PathBuf> {
        let p = std::fs::canonicalize(Path::new("/sys/dev/block").join(dev)).ok()?;
        if p.join("partition").exists() {
            p.parent().map(Path::to_path_buf)
        } else {
            Some(p)
        }
    }

    fn is_external(disk: &Path) -> bool {
        let usb = disk.components().any(|c| c.as_os_str().to_string_lossy().starts_with("usb"));
        usb || std::fs::read_to_string(disk.join("removable")).map(|s| s.trim() == "1").unwrap_or(false)
    }

    /// Desktops mount removable drives below /media or /run/media. Anywhere else the disk
    /// itself has to be external, and the system's own partitions (the EFI one is FAT32 too)
    /// never count: a device is written to as soon as it is found when an export was cut short.
    fn usable_point(point: &str, external: impl FnOnce() -> bool) -> bool {
        let p = Path::new(point);
        if ["/boot", "/efi"].iter().any(|s| p.starts_with(s)) || p == Path::new("/") {
            return false;
        }
        ["/media", "/run/media"].iter().any(|s| p.starts_with(s) && p != Path::new(s)) || external()
    }

    fn drives(mounts: &[Mount], external: impl Fn(&str) -> bool) -> Vec<Drive> {
        let mut seen: Vec<&str> = vec![];
        let mut found = vec![];
        for m in mounts {
            let Some(fs) = mac_fs(&m.fs) else { continue };
            if m.read_only || seen.contains(&m.dev.as_str()) || !usable_point(&m.point, || external(&m.dev)) {
                continue;
            }
            seen.push(&m.dev);
            let name = Path::new(&m.point).file_name().map(|s| s.to_string_lossy().to_string()).unwrap_or_default();
            found.push(Drive { root: m.point.clone(), name, fs: fs.to_string() });
        }
        found
    }

    pub fn list() -> Vec<Drive> {
        drives(&mounts(), |dev| disk_of(dev).map(|d| is_external(&d)).unwrap_or(false))
    }

    /// The block devices to unmount for `root`: its own first, then the other mounted
    /// partitions of the same disk.
    fn to_unmount(mounts: &[Mount], root: &str, disk: impl Fn(&str) -> Option<PathBuf>) -> Vec<String> {
        // The last mount on a path is the one that is visible.
        let Some(own) = mounts.iter().rev().find(|m| m.point == root) else { return vec![] };
        let mut out = vec![own.source.clone()];
        if let Some(d) = disk(&own.dev) {
            for m in mounts {
                if !out.contains(&m.source) && disk(&m.dev).as_ref() == Some(&d) {
                    out.push(m.source.clone());
                }
            }
        }
        out
    }

    /// Unmounts every partition of the disk behind `root`, so that it can be pulled out.
    /// Goes through udisks as the current user and never asks for a password.
    pub fn eject(root: &str) -> Result<(), String> {
        let devices = to_unmount(&mounts(), root, disk_of);
        if devices.is_empty() {
            return Err("it is no longer mounted".into());
        }
        for d in &devices {
            match std::process::Command::new("udisksctl").args(["unmount", "--no-user-interaction", "-b", d]).output() {
                Ok(o) if o.status.success() => {}
                Ok(o) => return Err(format!("{d}: {}", String::from_utf8_lossy(&o.stderr).trim())),
                Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Err("udisksctl was not found (package udisks2)".into()),
                Err(e) => return Err(e.to_string()),
            }
        }
        Ok(())
    }

    #[cfg(test)]
    mod tests {
        use super::*;

        const INFO: &str = r"28 1 259:2 / / rw,relatime shared:1 - ext4 /dev/nvme0n1p2 rw
30 28 259:1 / /boot/efi rw,relatime shared:2 - vfat /dev/nvme0n1p1 rw,fmask=0077
36 28 8:17 / /media/dj/MY\040USB rw,nosuid,nodev shared:3 - vfat /dev/sdb1 rw,uid=1000,errors=remount-ro
37 28 8:18 / /run/media/dj/SECOND rw,nosuid - exfat /dev/sdb2 rw,uid=1000
38 28 8:33 / /media/dj/DAMAGED rw,nosuid - vfat /dev/sdc1 ro,uid=1000,errors=remount-ro
39 28 8:49 / /media/dj/Backup rw,nosuid - ext4 /dev/sdd1 rw
40 28 8:65 / /mnt/stick rw - vfat /dev/sde1 rw
41 28 259:3 / /mnt/data rw - vfat /dev/nvme0n1p3 rw
42 28 8:17 / /home/dj/same rw - vfat /dev/sdb1 rw
43 28 8:81 / /media/dj/Mac rw - hfsplus /dev/sdf1 rw";

        fn info() -> Vec<Mount> {
            INFO.lines().filter_map(parse_line).collect()
        }

        #[test]
        fn finds_only_writable_player_drives() {
            assert_eq!(info().len(), 10);
            let got: Vec<(String, String, String)> = drives(&info(), |d| d.starts_with("8:")).into_iter().map(|d| (d.root, d.name, d.fs)).collect();
            let want = [("/media/dj/MY USB", "MY USB", "msdos"), ("/run/media/dj/SECOND", "SECOND", "exfat"), ("/mnt/stick", "stick", "msdos"), ("/media/dj/Mac", "Mac", "hfs")];
            assert_eq!(got, want.map(|(a, b, c)| (a.to_string(), b.to_string(), c.to_string())));
        }

        #[test]
        fn system_partitions_never_count() {
            for p in ["/", "/boot", "/boot/efi", "/efi"] {
                assert!(!usable_point(p, || true), "{p}");
            }
            assert!(!usable_point("/mediafiles", || false));
        }

        #[test]
        fn unescapes_names() {
            assert_eq!(unescape(r"a\040b\134c\011").as_deref(), Some("a b\\c\t"));
            assert_eq!(unescape(r"end\04").as_deref(), Some(r"end\04"));
            assert_eq!(unescape("Größe").as_deref(), Some("Größe"));
        }

        #[test]
        fn eject_takes_all_partitions_of_the_disk() {
            let disk = |d: &str| Some(PathBuf::from(if d == "8:17" || d == "8:18" { "sdb" } else { d }));
            assert_eq!(to_unmount(&info(), "/media/dj/MY USB", disk), ["/dev/sdb1", "/dev/sdb2"]);
            assert_eq!(to_unmount(&info(), "/mnt/stick", disk), ["/dev/sde1"]);
            assert!(to_unmount(&info(), "/media/dj/GONE", disk).is_empty());
        }
    }
}
