# esp32-c6 (rv32imac) PIE
# RISC-V GCC has no Arm -mpic-register / -msingle-pic-base /
# -mno-pic-data-is-text-relative. Kernel sets gp = relocated GOT (Arm r9).
# After link, Toolchain/GCC/toolchain.sh postbuild <elf> runs emr_riscv_pie_gpify.py
# to rewrite PC+0x80000000 GOT loads into gp-relative accesses.
CPU_CFLAGS = -march=rv32imac_zicsr_zifencei -mabi=ilp32 -ffunction-sections -fdata-sections -fpic -mno-relax -msmall-data-limit=0
CPU_LDFLAGS = -nostartfiles -Wl,--gc-sections -Wl,--no-relax -static

CPU_MEM_RANGES_NEEDS_EXP_ROUNDING=1
