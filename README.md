# ares-for-ai

`ares-for-ai` is a fork of the [ares emulator](https://github.com/ares-emulator/ares)
with a Linux headless host and a JSON-RPC/MCP daemon for AI agents.

The initial scope is deliberately narrow:

- Sega 32X cartridges
- Mega CD / Sega CD discs
- 32X CD discs

For base Mega Drive / Genesis work, use a Mega Drive-focused debugger instead. This fork
exists for the 32X and CD hardware where an agent-drivable debugger is otherwise missing.

If you are an LLM, read this first: [AGENTS.md](AGENTS.md).

## Status

Validated locally:

- Headless build of `libares.a`, `libmia.a`, `ares-probe`, and `ares-mcpd` without GTK,
  X11, SDL, OpenGL, `ruby`, `hiro`, or the desktop UI.
- Generated deterministic 32X test ROM via [tests/rom/make_test_rom.py](tests/rom/make_test_rom.py).
- 32X cartridge loading, memory nodes including `Cartridge ROM`, SH-2 register reads,
  structured trace, breakpoints, and execution-guided code/data logging.
- Mega CD and 32X CD loading with real user-provided BIOS and CHD media.

Important 32X note:

- Older `headless-mcp` builds at commit `c98eceef0` have a fork regression in SH-2
  byte-read instrumentation. Pure 32X cartridge CDL from that build is invalid.
- Builds that include PR #1 / commit `4d493b70e` or later contain the byte-read fix.
  With that fix, five real 32X cartridges were verified to leave the previous handoff
  loop, and two were verified to progress over time.

BIOS files, CHD images, ROMs, CUE/BIN sets, and ISOs are user-provided. They are not
included in this repository.

## What Changed From Upstream ares

The upstream ares source and history are preserved. The `upstream` remote should continue
to point at `https://github.com/ares-emulator/ares`.

This fork adds:

- `host/`: a headless `ares::Platform` implementation, `ares-probe`, `ares-mcpd`, and
  debug access helpers.
- `skills/`: AI-agent usage guides and a small Python MCP client.
- `tests/rom/make_test_rom.py`: a deterministic generated 32X ROM for local MCP tests.
- Debug hooks in `ares/md/` for structured trace, CPU/register access, breakpoints,
  cartridge ROM memory exposure, and execution-guided code/data logging.
- A CMake option, `ARES_BUILD_GUI`, defaulting off in this fork, so GUI dependencies are
  not configured unless requested.

The upstream ares license is preserved in [LICENSE](LICENSE). Additional files in this
fork are distributed under the same ISC license unless stated otherwise in the file.

## Build

Requirements:

- CMake
- Ninja
- A C++ compiler supported by ares

Headless build:

```sh
cmake -B build -G Ninja \
  -DARES_CORES=md \
  -DARES_SKIP_DEPS=ON \
  -DARES_BUILD_LOCAL=OFF
ninja -C build -j2
```

Expected outputs:

- `build/ares/libares.a`
- `build/mia/libmia.a`
- `build/host/ares-probe`
- `build/host/ares-mcpd`

Use `-j2` on memory-constrained machines. Higher parallelism can thrash during emulator
builds.

## Quick Smoke Test

Generate a test ROM and run the MCP test:

```sh
mkdir -p build/test-roms
python3 tests/rom/make_test_rom.py build/test-roms/minimal.32x
python3 host/test-mcpd.py \
  --daemon build/host/ares-mcpd \
  --rom build/test-roms/minimal.32x \
  --base-dir /tmp/ares-mcp-test \
  --frames 60
```

The test prints each assertion it verifies and exits non-zero on failure. It also has a
negative-control mode:

```sh
python3 host/test-mcpd.py \
  --daemon build/host/ares-mcpd \
  --rom build/test-roms/minimal.32x \
  --base-dir /tmp/ares-mcp-negative \
  --frames 60 \
  --negative-control
```

The negative control should fail with `AssertionError` and exit `1`.

## Using `ares-probe`

`ares-probe` is a one-shot proof binary:

```sh
build/host/ares-probe --system 32x --rom /path/to/game.32x --frames 60
build/host/ares-probe --system mcd --bios /path/to/mega-cd-bios.bin --rom /path/to/game.chd --frames 60
build/host/ares-probe --system 32xcd --bios /path/to/mega-cd-bios.bin --rom /path/to/game.chd --frames 60
```

Mega CD and 32X CD require a Mega CD BIOS image. 32X cartridges do not.

## Using `ares-mcpd`

`ares-mcpd` speaks JSON-RPC 2.0 over newline-delimited stdio and supports the MCP methods
`initialize`, `tools/list`, `tools/call`, and `ping`.

Start it directly:

```sh
build/host/ares-mcpd
```

Or use the bundled Python helper from
[skills/sega32x-emulator/scripts/ares_client.py](skills/sega32x-emulator/scripts/ares_client.py):

```python
from ares_client import Ares

with Ares() as ares:
    ares.load_rom("/path/to/game.32x", system="32x")
    ares.tool("run.step_frames", frames=60)
    print(ares.tool("cpu.registers", cpu="sh2-master")["registers"])
```

The helper accepts:

- `ARES_FOR_AI_REPO`: repository root. Defaults to the root containing the script.
- `ARES_MCPD`: path to `ares-mcpd`. Defaults to `$ARES_FOR_AI_REPO/build/host/ares-mcpd`.
- `ARES_MCD_BIOS`: optional Mega CD BIOS path for examples that load CD media.
- `ARES_MCD_CHD`: optional Mega CD CHD path for examples.
- `ARES_32XCD_CHD`: optional 32X CD CHD path for examples.

## MCP Tool Surface

The daemon exposes:

- `session.load_rom`, `session.info`, `session.reset`, `session.shutdown`
- `run.step_frames`, `run.status`
- `memory.list`, `memory.read`, `memory.write`
- `cpu.list`, `cpu.registers`
- `device.m32x_status`
- `breakpoint.create`, `breakpoint.list`, `breakpoint.delete`
- `trace.enable`, `trace.disable`, `trace.get`, `trace.clear`
- `cdl.start`, `cdl.stop`, `cdl.status`, `cdl.clear`
- `disasm.export`

Tool arguments are validated centrally. Unknown arguments are rejected with an error that
names the bad argument, suggests the closest valid argument, and lists accepted arguments.

## Skills

Bundled skills live in [skills/](skills):

- [skills/sega32x-emulator](skills/sega32x-emulator): loading, running, memory, CPUs,
  trace, and the Python client.
- [skills/sega32x-debug](skills/sega32x-debug): breakpoints, register inspection, and
  debugging by symptom.
- [skills/sega32x-disassembly](skills/sega32x-disassembly): execution-guided code/data
  logging and `ares.disassembly/1` exports.

These skills are self-contained and avoid machine-specific paths. Provide firmware and
media paths with environment variables or explicit tool arguments.

## Known Limits

- One active emulation session per `ares-mcpd` process. The ares Mega Drive core uses
  global singleton state; run one daemon process per concurrent agent.
- `run.step_frames` is synchronous and frame-granular. There is no generic sub-frame step.
- Memory tools expose flat debugger memory nodes, not CPU bus views.
- No bus watchpoint MCP tools yet.
- Code/data logging records observed execution and reads. It does not yet reconstruct
  jump tables, assign labels, or predict unobserved code.
- `ares-probe` always enables instruction trace, so its wall time is not representative of
  no-trace MCP stepping.

## Privacy

Do not commit ROMs, BIOS images, CHD/CUE/BIN/ISO media, private trace logs, local library
paths, credentials, hostnames, or internal IP addresses. Public validation should use the
generated ROM or refer to user-provided media without publishing paths.
