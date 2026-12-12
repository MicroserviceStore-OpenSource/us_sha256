#!/usr/bin/env bash
# CPU-local toolchain hook. Commands: postbuild [prebuild later].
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
		exit 0
		;;
	*)
		echo "toolchain.sh: unknown command: $cmd" >&2
		exit 1
		;;
esac
