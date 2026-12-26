#!/usr/bin/env bash
set -euo pipefail

#
# Compares the C code with the app's pdb.rs, byte for byte.
# usage: tests/parity.sh PARITY_BINARY RUSTREF_BINARY REKORDCRATE_DATA_DIR
#

if [[ "$#" -ne 3 ]]; then
	printf '%s\n' "usage: parity.sh PARITY RUSTREF DATA_DIR" >&2
	exit 2
fi

readonly C_PARITY="$1"
readonly C_RUSTREF="$2"
readonly C_DATA="$3"

G_TMP="$(mktemp -d)"
trap 'rm -rf -- "${G_TMP}"' EXIT
G_COUNT=0
G_FAILED=0

#
# Runs one command in both programs and compares the output
#

compare() {
	local L_CMD="$1"
	local L_FILE="$2"
	local L_OK=1

	rm -f -- "${G_TMP}/c" "${G_TMP}/rust"
	if [[ "${L_CMD}" == "rewrite" ]]; then
		"${C_PARITY}" "${L_CMD}" "${L_FILE}" "${G_TMP}/c" || L_OK=0
		"${C_RUSTREF}" "${L_CMD}" "${L_FILE}" "${G_TMP}/rust" || L_OK=0
	else
		"${C_PARITY}" "${L_CMD}" "${L_FILE}" > "${G_TMP}/c" || L_OK=0
		"${C_RUSTREF}" "${L_CMD}" "${L_FILE}" > "${G_TMP}/rust" || L_OK=0
	fi
	if [[ ! -s "${G_TMP}/c" ]] || ! cmp -- "${G_TMP}/c" "${G_TMP}/rust"; then
		L_OK=0
	fi

	G_COUNT=$((G_COUNT + 1))
	if [[ "${L_OK}" -eq 0 ]]; then
		printf 'DIFFERENT: %s %s\n' "${L_CMD}" "${L_FILE}"
		G_FAILED=$((G_FAILED + 1))
	fi
}

#
# Writes strings around every limit of the encoding
#

make_strings() {
	local L_LEN

	printf '%s\n' "" "Pink" "DEOQ91710032" "Ünïcødé ✓" "𝄞 clef" "tab	inside"
	for L_LEN in 125 126 127 254 255 256 300; do
		printf '%*s\n' "${L_LEN}" "" | tr ' ' 'x'
		printf '%*s\n' "${L_LEN}" "" | sed 's/ /é/g'
		printf '%*s\n' "${L_LEN}" "" | sed 's/ /𝄞/g'
		printf '%*s𝄞\n' "${L_LEN}" "" | tr ' ' 'y'
	done
}

while IFS= read -r -d '' G_FILE; do
	compare rows "${G_FILE}"
	compare rewrite "${G_FILE}"
done < <(find "${C_DATA}" -name '*.pdb' -print0)

while IFS= read -r -d '' G_FILE; do
	compare decode "${G_FILE}"
done < <(find "${C_DATA}" \( -name '*_page*.bin' -o -name 'ANLZ0000.DAT' \) -print0)

make_strings > "${G_TMP}/strings"
compare encode "${G_TMP}/strings"

printf '%d comparisons, %d different\n' "${G_COUNT}" "${G_FAILED}"
if [[ "${G_COUNT}" -lt 2 || "${G_FAILED}" -ne 0 ]]; then
	exit 1
fi
