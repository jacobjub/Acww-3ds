cd "$(dirname "$0")/../../.." && sh src/port/test/build.sh | grep -v "swp\|Assembler mess"
${PYTHON:-python} -I tools/porttest.py rom/acww.nds "$@" 2>&1 | cut -c1-700
