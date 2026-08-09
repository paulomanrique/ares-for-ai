---
name: sega32x-emulator
description: 'Run and inspect Sega 32X, Mega CD / Sega CD, and 32X CD software on ares-for-ai headlessly over MCP. Use for 32X SH-2 registers, 32X/CD memory nodes, frame stepping, trace capture, and BIOS-backed CD/32X CD sessions. Do NOT use for base Mega Drive / Genesis work: load megadrive-emulator, megadrive-debug, or megadrive-disassembly instead, because Exodus has Active Disassembly and bus watchpoints for plain MD. Triggers on "32X emulator", "Mega CD", "Sega CD", "32X CD", "SH-2 registers", "ares-mcpd", "ares-for-ai", "read 32X SDRAM", "run CD32X".'
---

# ares-for-ai - running 32X and Mega CD code

ares-for-ai is a headless fork of ares focused on Sega 32X, Mega CD / Sega CD, and
32X CD. It exposes the ares Mega Drive core over MCP so an agent can load software, step
frames synchronously, read flat debugger memory nodes, inspect CPU registers, and capture
instruction trace.

## Routing

Use this skill for:

- 32X cartridges: two SH-2 CPUs plus the base 68000.
- Mega CD / Sega CD discs: base 68000 plus the sub-CPU 68000 and CD memories.
- 32X CD discs: both SH-2s, both 68000s, 32X memory, and CD memory.

For pure 32X cartridges, use a build with the byte-read fix from PR #1 / commit
`4d493b70e` or later. Published `headless-mcp` `c98eceef0` has a fork regression in
SH-2 byte-read instrumentation, but the fix has been verified with five real cartridges
exiting the handoff loop. Mega CD and 32X CD remain validated.

Do not use this for plain Mega Drive / Genesis ROMs unless you only need an ares-specific
comparison. For base MD, use the `megadrive-*` skills and Exodus: it has Active
Disassembly, bus watchpoints, richer device reflection, and a better debugger surface for
that system.

## Build

```sh
cmake -B build -G Ninja -DARES_CORES=md -DARES_SKIP_DEPS=ON -DARES_BUILD_LOCAL=OFF
ninja -C build -j2
```

Use `-j2` on memory-constrained hosts. The GUI is off by default in this fork; the deliverables are
`build/ares/libares.a`, `build/mia/libmia.a`, `build/host/ares-probe`, and
`build/host/ares-mcpd`.

## Two ways in

**`ares-probe`** is a one-shot proof binary:

```sh
./tests/rom/make_test_rom.py /tmp/ares-generated-minimal.32x
./build/host/ares-probe --system 32x --rom /tmp/ares-generated-minimal.32x --frames 2 --trace-lines 2
```

It loads, powers, steps frames, prints the system, game, elapsed emulation time, memory
nodes, and trace lines, then exits non-zero if no trace was captured.

**`ares-mcpd`** is the JSON-RPC 2.0 daemon over newline-delimited stdio. It supports:

| Group | Tools |
|---|---|
| `session.*` | `load_rom`, `info`, `reset`, `shutdown` |
| `run.*` | `step_frames`, `status` |
| `memory.*` | `list`, `read`, `write` |
| `cpu.*` | `list`, `registers` |
| `breakpoint.*` | `create`, `list`, `delete` |
| `trace.*` | `enable`, `disable`, `get`, `clear` |
| `cdl.*` | `start`, `stop`, `status`, `clear` |
| `disasm.*` | `export` |

Every tool rejects undeclared arguments. If you typo `frames` as `framse`, the daemon
returns an error naming `framse`, suggesting `frames`, and listing accepted arguments.

## Client

Use `scripts/ares_client.py` from this skill directory rather than re-deriving the
stdio framing.

```python
from ares_client import Ares

rom = "/tmp/ares-generated-minimal.32x"

with Ares() as ares:
    loaded = ares.load_rom(rom, system="32x")
    ares.tool("trace.enable")
    stepped = ares.tool("run.step_frames", frames=2)
    memories = ares.tool("memory.list")["memories"]
    cpus = ares.tool("cpu.list")["cpus"]
    regs = ares.tool("cpu.registers", cpu="sh2-master")["registers"]
    trace = ares.tool("trace.get", limit=3)["lines"]
    print("loaded", loaded["system"], loaded["game"])
    print("frames", stepped["frames"], "breakpoint_hit", stepped["breakpoint_hit"])
    print("memory_count", len(memories), "has_sdram", any(m["name"] == "32X SDRAM" for m in memories))
    print("cpus", ",".join(cpu["id"] for cpu in cpus))
    print("sh2_master_pc", next(r["display"] for r in regs if r["name"] == "pc"))
    print("trace_components", ",".join(line["component"] for line in trace))
```

Executed output with the generated test ROM:

```text
loaded Mega 32X ares-generated-minimal
frames 2 breakpoint_hit None
memory_count 9 has_sdram True
cpus m68k,sh2-master,sh2-slave
sh2_master_pc 0x0000019a
trace_components SHS,SHS,SHS
```

## Loading software

The system names accepted by `session.load_rom` and `Ares.load_rom` are:

| System | `system` | Firmware |
|---|---|---|
| 32X cartridge | `32x` | none |
| Mega CD / Sega CD | `mcd` | `bios` required |
| 32X CD | `32xcd` | `bios` required |

Mega CD and 32X CD need a Mega CD BIOS image. BIOS and media files are supplied by the
user and are not included in this repository. For examples, prefer:

- `ARES_MCD_BIOS`: Mega CD BIOS image.
- `ARES_MCD_CHD`: Mega CD / Sega CD CHD image.
- `ARES_32XCD_CHD`: 32X CD CHD image.

Never commit, upload, copy, or embed a ROM, BIOS, CHD, ISO, or CUE.

32X CD example, executed with Redump CHD media:

```python
from ares_client import Ares
import os

bios = os.environ["ARES_MCD_BIOS"]
rom = os.environ["ARES_32XCD_CHD"]

with Ares() as ares:
    loaded = ares.load_rom(rom, system="32xcd", bios=bios)
    ares.tool("trace.enable")
    stepped = ares.tool("run.step_frames", frames=2)
    memories = ares.tool("memory.list")["memories"]
    cpus = ares.tool("cpu.list")["cpus"]
    trace = ares.tool("trace.get", limit=2)["lines"]
    print("loaded", loaded["system"], loaded["game"])
    print("frames", stepped["frames"])
    print("has_cd_wram", any(m["name"] == "CD WRAM" for m in memories))
    print("has_32x_sdram", any(m["name"] == "32X SDRAM" for m in memories))
    print("cpus", ",".join(cpu["id"] for cpu in cpus))
    print("trace_components", ",".join(line["component"] for line in trace))
```

Observed output:

```text
loaded Mega CD 32X Corpse Killer (USA) (Sega CD 32X)
frames 2
has_cd_wram True
has_32x_sdram True
cpus m68k,sh2-master,sh2-slave,mcd-m68k
trace_components SHS,SHS
```

Mega CD validation used the same pattern with `system="mcd"`, `bios=os.environ["ARES_MCD_BIOS"]`,
and `rom=os.environ["ARES_MCD_CHD"]`. The MCP result reported `Mega CD`, stepped frames,
`CD PRAM`, `CD WRAM`, and CPUs `m68k,mcd-m68k`.

## Memory

Call `memory.list` after loading a session. Handles are opaque and never reused; a stale
handle fails rather than resolving to a different object.

Important nodes:

- 32X: `32X SDRAM`, `32X DRAM`, `32X CRAM`, and `Cartridge ROM` for cartridges.
- Mega CD: `CD PRAM`, `CD WRAM`, `CD BRAM`, `CD PCM RAM`.
- 32X CD: both the 32X and CD groups.

`memory.read` and `memory.write` operate on these flat debugger memory nodes, not through
a CPU bus view. They refuse while `run.step_frames` is active; the daemon does not hide a
stop in order to satisfy a read.

## CPUs and registers

`cpu.list` returns IDs:

- `m68k` - base Mega Drive 68000.
- `sh2-master` and `sh2-slave` - 32X only.
- `mcd-m68k` - Mega CD sub-CPU when present.

`cpu.registers` returns `name`, raw integer `value`, and human `display`. For SH-2, the
register list includes `r0` through `r15`, `pc`, `pr`, `gbr`, `vbr`, `mach`, `macl`,
`sr`, and status flags.

## Trace

`trace.enable` enables all instruction tracers exposed by the loaded system. For 32X CD
that is currently five tracers. By default `trace.get` returns structured records with
`component`, `cpu`, `pc`, `pc_hex`, `cycle`, `opcode`, and `width`. Pass
`include_text=1` to `trace.enable` only when you need formatted disassembly text.

Trace is real and now cheap enough for short windows. Before structured trace, all-text
trace cost 33.112 s for 60 frames versus 0.666 s without trace. With structured trace,
the same run measured 0.743 s without text and 1.125 s with text. Enable trace
close to the code you care about.

## Code/Data Logging

For execution-guided code/data analysis, load `sega32x-disassembly`. The short version:
`cdl.start`, run frames, `cdl.stop`, then `disasm.export(format="json")` for
`ares.disassembly/1` or `format="text"` for a readable listing.

## Limits

- One active session per daemon process. ares cores use global singletons; start one
  `ares-mcpd` process per concurrent session.
- A simple MCP run measured max RSS around 300 MB including the Python client and daemon
  child.
- The client creates a private `base_dir` by default. Keep that isolation when running
  multiple agents.
- Code/data logging exists through `cdl.*` and `disasm.export`, but there is no jump-table
  reconstruction, unobserved-code prediction, or labels yet. For base MD code/data
  separation, use Exodus via `megadrive-disassembly`.
- No bus watchpoints yet. Breakpoints exist; watchpoint tools do not.
- `run.step_frames` is synchronous and frame-granular. There is no generic sub-frame step.
- `ares-probe` always enables instruction trace; do not use its wall time as no-trace
  performance.
