#!/usr/bin/env bash
# Esp32_C6 toolchain hook. Commands: postbuild [prebuild later].
# postbuild: RISC-V PIE - rewrite PC+0x80000000 RAM/GOT accesses to gp-relative.
set -euo pipefail

if [ "$#" -lt 1 ]; then
	echo "toolchain.sh: usage: toolchain.sh <command> [args...]" >&2
	exit 1
fi

cmd=$1
shift

case "$cmd" in
	postbuild)
		# Args: <elf>
		if [ "$#" -lt 1 ] || [ -z "${1:-}" ]; then
			echo "toolchain.sh postbuild: usage: toolchain.sh postbuild <elf>" >&2
			exit 1
		fi
		ELF=$1
		DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
		GPIFY=$DIR/emr_riscv_pie_gpify.py
		if [ ! -f "$ELF" ]; then
			echo "toolchain.sh postbuild: ELF not found: $ELF" >&2
			exit 1
		fi
		if [ ! -f "$GPIFY" ]; then
			echo "toolchain.sh postbuild: emr_riscv_pie_gpify.py missing next to this script" >&2
			exit 1
		fi
		PY=${EMR_PYTHON:-python}
		echo "PIE gpify (RISC-V RAM/GOT auipc -> gp)..."
		"$PY" "$GPIFY" "$ELF"
		;;
	*)
		echo "toolchain.sh: unknown command: $cmd" >&2
		exit 1
		;;
esac
