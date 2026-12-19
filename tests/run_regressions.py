"""Pruebas de control, nivel de agua y sonda en RV32 sin conectar la placa."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--gcc", default="riscv32-esp-elf-gcc", help="Ruta del compilador de pruebas")
parser.add_argument("--idf", default=os.environ.get("IDF_PATH"), type=Path, help="Directorio de ESP-IDF")
parser.add_argument("--deps", type=Path, help="Directorio con Unicorn y pyelftools")
args = parser.parse_args()
if not args.idf:
    parser.error("Indique --idf o defina IDF_PATH")
if args.deps:
    sys.path.insert(0, str(args.deps.resolve()))

from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_RISCV, UC_MODE_RISCV32
from unicorn.riscv_const import (
    UC_RISCV_REG_A0, UC_RISCV_REG_GP, UC_RISCV_REG_PC, UC_RISCV_REG_RA, UC_RISCV_REG_SP,
)

tests = Path(__file__).resolve().parent
root = tests.parent
src = root / "firmware" / "main"
cjson = args.idf.resolve() / "components" / "json" / "cJSON"
if not (cjson / "cJSON.c").is_file():
    parser.error("Falta components/json/cJSON/cJSON.c en ESP-IDF")
out = root / "build-tests"
out.mkdir(exist_ok=True)
suites = {
    "rpc": ("run_tests", "test_count"),
    "sequence": ("run_sequence_tests", "sequence_checks"),
    "water": ("run_water_tests", "water_checks"),
    "probe": ("probe_selftest", "probe_selftest_count"),
    "modes": ("run_mode_tests", "mode_checks"),
}
with TemporaryDirectory(dir=out, prefix="control-") as tmp:
    work = Path(tmp)
    elf = work / "control-and-probe.elf"
    subprocess.run([
        args.gcc, "-march=rv32imc_zicsr_zifencei", "-mabi=ilp32", "-O2",
        "-nostdlib", "-ffreestanding", "-msmall-data-limit=0", "-ffunction-sections",
        "-fdata-sections", "-Wl,--gc-sections", "-Wl,-Ttext=0x10000", "-Wl,-e,run_tests",
        *["-Wl,-u," + symbol for pair in suites.values() for symbol in pair],
        "-I" + str(src), "-I" + str(cjson),
        tests / "test_rpc_control.c", tests / "test_sequence.c", tests / "test_water_level.c",
        tests / "test_modes.c",
        src / "rpc_control.c", src / "water_level.c", src / "probe_protocol.c",
        src / "probe_selftest.c", cjson / "cJSON.c",
        "-Wl,--start-group", "-lc", "-lm", "-lgcc", "-lnosys", "-Wl,--end-group",
        "-o", elf,
    ], check=True, env=dict(os.environ, TEMP=str(work), TMP=str(work), TMPDIR=str(work)))

    cpu = Uc(UC_ARCH_RISCV, UC_MODE_RISCV32)
    cpu.mem_map(0, 0x400000)
    with elf.open("rb") as stream:
        image = ELFFile(stream)
        for segment in image.iter_segments():
            if segment["p_type"] == "PT_LOAD":
                cpu.mem_write(segment["p_vaddr"], segment.data())
        addresses = {s.name: s["st_value"] for s in image.get_section_by_name(".symtab").iter_symbols()}
if "__global_pointer$" in addresses:
    cpu.reg_write(UC_RISCV_REG_GP, addresses["__global_pointer$"])


def call(name):
    cpu.reg_write(UC_RISCV_REG_SP, 0x3ffff0)
    cpu.reg_write(UC_RISCV_REG_RA, 0x300000)
    cpu.emu_start(addresses[name], 0x300000, count=20_000_000)
    if cpu.reg_read(UC_RISCV_REG_PC) != 0x300000:
        raise RuntimeError(f"{name} no terminó dentro del límite de instrucciones")
    return cpu.reg_read(UC_RISCV_REG_A0)


results = {}
for suite, (run, count) in suites.items():
    line = call(run)
    checks = call(count)
    results[suite] = {"checks": checks, "failed_line": line, "passed": line == 0 and checks > 0}
report = {
    "method": "Firmware C y cJSON de ESP-IDF en RV32 con Unicorn",
    "suites": results,
    "checks": sum(item["checks"] for item in results.values()),
    "passed": all(item["passed"] for item in results.values()),
    "hardware_tested": False,
}
(out / "regressions.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
print(json.dumps(report))
sys.exit(not report["passed"])
