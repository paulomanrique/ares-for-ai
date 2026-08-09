---
name: sega32x-debug
description: 'Debug Sega 32X, Mega CD / Sega CD, and 32X CD execution with ares-for-ai over MCP: breakpoints, run.step_frames breakpoint_hit results, SH-2 and 68000 register inspection, memory reads/writes, and instruction trace by symptom. Do NOT use for base Mega Drive / Genesis debugging; use megadrive-debug instead because Exodus has bus watchpoints and richer MD device debugging. Triggers on "32X breakpoint", "SH-2 crash", "Mega CD hang", "32X CD debug", "read SH-2 PC", "trace 32X", "why did CD code hang".'
---

# Debugging on ares-for-ai

Read `sega32x-emulator` first. This skill assumes its session model, the
`ares_client.py` helper, and the routing rule: ares-for-ai is for 32X, Mega CD, and
32X CD. For plain Mega Drive / Genesis, use `megadrive-debug` on Exodus instead.

For pure 32X cartridge debugging, use a build with ares-for-ai PR #1 or later. Published
`headless-mcp` `c98eceef0` has a fork byte-read regression; PR #1 has been verified with
five real cartridges exiting the handoff loop. Mega CD and 32X CD remain validated.

## Where to start, by symptom

| Symptom | Reach for |
|---|---|
| SH-2 code hangs or sleeps forever | `trace.enable`, `run.step_frames`, then `trace.get` |
| Need to stop at a known SH-2 or 68000 address | `breakpoint.create`, then inspect `run.step_frames()["breakpoint_hit"]` |
| Need current SH-2 state | `cpu.registers` for `sh2-master` or `sh2-slave` |
| Need Mega CD sub-CPU state | `cpu.registers` for `mcd-m68k` |
| Need to inspect 32X or CD RAM | `memory.list`, then `memory.read` |
| Need to prove cartridge bytes are mapped | read `Cartridge ROM` and compare to the file |
| Need to separate code from data | load `sega32x-disassembly` and use `cdl.*` + `disasm.export` |

If the question is "what wrote to this bus address?", ares-for-ai does not have that yet.
For base MD, use Exodus watchpoints through `megadrive-debug`. For 32X/CD, fall back to
breakpoints plus trace and report the missing watchpoint as a limitation.

## Breakpoints

Breakpoints are exposed through the local GDB-server engine inside ares, but the MCP
surface is request/response only. A hit is reported in the result of `run.step_frames`
as `breakpoint_hit`; there is no async push notification to wait for.

This shape is deliberate: it fits MCP clients that issue a request and wait for a result,
and avoids the class of emulator integrations where a background notification arrives on
a stream the agent is not reading.

Executed example:

```python
from ares_client import Ares

rom = "/tmp/ares-generated-minimal.32x"

with Ares() as ares:
    ares.load_rom(rom, system="32x")
    bp = ares.tool("breakpoint.create", cpu="sh2-slave", address=0x18c)
    stepped = ares.tool("run.step_frames", frames=2)
    listed = ares.tool("breakpoint.list")["breakpoints"]
    regs = ares.tool("cpu.registers", cpu="sh2-slave")["registers"]
    ares.tool("breakpoint.delete", breakpoint=bp["handle"])
    print("breakpoint", bp["handle"], bp["cpu"], bp["display"])
    print("hit", stepped["breakpoint_hit"]["handle"], stepped["breakpoint_hit"]["hit"])
    print("listed_hit", listed[0]["handle"], listed[0]["hit"])
    print("sh2_slave_pc", next(r["display"] for r in regs if r["name"] == "pc"))
```

Observed output:

```text
breakpoint b2 sh2-slave 0x0000018c
hit b2 True
listed_hit b2 True
sh2_slave_pc 0x00000190
```

Breakpoint CPU IDs:

- `m68k`
- `mcd-m68k`
- `sh2-master`
- `sh2-slave`

When any SH-2 breakpoint is active, the SH-2 recompiler is disabled so the hook runs per
instruction. It is re-enabled when the last breakpoint is deleted, on session shutdown,
and before loading a fresh session.

## Registers and state at a hit

After `run.step_frames` returns a non-null `breakpoint_hit`, the machine is halted. Read
state immediately with `cpu.registers` for the hit CPU. Do not call `run.step_frames`
again until you have recorded what you need; the next step continues from the halt state.

## Trace

Use `trace.enable`, `run.step_frames`, and `trace.get` to answer "what was it doing right
before the symptom?"

Components identify the source: `CPU` for the base 68000, `SHM` and `SHS` for the 32X
SH-2s, `APU` for Z80/audio-side traces, and CD components when exposed by ares.

Trace captures text lines from ares's own tracers. It is a ring buffer of the most recent
4096 lines in the current host. Long trace windows are expensive; enable trace late and
clear it before the code path you care about.

## Memory inspection

`memory.list` gives handles for flat debugger memory nodes:

- `32X SDRAM`, `32X DRAM`, `32X CRAM`
- `CD PRAM`, `CD WRAM`, `CD BRAM`, `CD PCM RAM`
- `Cartridge ROM` for 32X cartridges

Read only while stopped between `run.step_frames` calls. The tool will not pause a
running emulation to satisfy the read; hidden stops perturb timing and are forbidden by
design.

## What is not here

- No watchpoints yet.
- Code/data logging exists in `sega32x-disassembly`; this debug skill does not cover
  jump-table reconstruction or labels.
- No async events; breakpoint hits are returned by `run.step_frames`.
- No sub-frame stepping. If you need instruction-level movement, use a breakpoint at the
  next address you care about and step frames until it hits.
