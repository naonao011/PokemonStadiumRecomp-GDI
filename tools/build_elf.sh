#!/usr/bin/env bash
# Builds disasm/build/pokestadium-us.elf. Run inside WSL (Ubuntu); called by build_gdi.ps1.
set -e
for tool in make gcc git python3 mips-linux-gnu-ld; do
    command -v "$tool" >/dev/null || {
        echo "Missing $tool. In WSL run:"
        echo "  sudo apt update && sudo apt install make git build-essential binutils-mips-linux-gnu python3 python3-pip python3-venv"
        exit 1
    }
done
cd "$(dirname "$0")/../disasm"

# One virtualenv, on the Linux filesystem, used both by the Makefile (VENV=)
# and by the helper scripts that run "#!/usr/bin/env python3" (PATH).
export VENV="$HOME/.psr-venv"
rm -rf "$VENV"
python3 -m venv "$VENV"
export PATH="$VENV/bin:$PATH"
python3 -m pip install -U pip
python3 -m pip install -r requirements.txt
python3 -c "import crunch64, splat" || { echo "Python packages failed to install (see messages above)"; exit 1; }

# Newer binutils (Ubuntu 24.04+) refuse "objcopy" on empty input, but a few
# extracted assets are legitimately 0 bytes. Make those become empty objects.
python3 - <<'PY'
import re
p = "Makefile"
s = open(p).read()
old = "\t$(V)$(OBJCOPY) -I binary -O elf32-big $< $@\n"
new = ("\t$(V)if [ -s $< ]; then $(OBJCOPY) -I binary -O elf32-big $< $@; "
       "else printf '' | $(AS) $(ASFLAGS) $(ENDIAN) -o $@ -; fi\n")
if new in s:
    pass
elif old in s:
    open(p, "w").write(s.replace(old, new))
else:
    print("WARNING: could not patch the .bin -> .o rule in the Makefile")
PY

make VENV="$VENV" init
make VENV="$VENV"
test -f build/pokestadium-us.elf
