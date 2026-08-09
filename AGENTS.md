# Instructions for LLM Agents

This repository is a headless/MCP fork of ares for Sega 32X, Mega CD / Sega CD, and
32X CD work. Read this before driving `ares-mcpd`.

## Routing

Use `ares-for-ai` for:

- 32X cartridges
- Mega CD / Sega CD discs
- 32X CD discs

Do not use it as the first choice for plain Mega Drive / Genesis debugging or
disassembly. This fork is focused on the extra 32X/CD hardware.

Pure 32X cartridge support requires the byte-read fix from PR #1 / commit `4d493b70e` or
later. Do not trust pure-32X cartridge CDL from published `headless-mcp` commit
`c98eceef0`; that build has a fork byte-read regression.

## Build

```sh
cmake -B build -G Ninja \
  -DARES_CORES=md \
  -DARES_SKIP_DEPS=ON \
  -DARES_BUILD_LOCAL=OFF
ninja -C build -j2
```

Use `-j2` on memory-constrained hosts.

## Session Model

`ares-mcpd` supports one active emulation session per process. This is a deliberate limit:
the ares Mega Drive core has global singleton state.

For concurrent agents:

- Start one `ares-mcpd` process per agent.
- Give each session a distinct `base_dir`.
- Shut sessions down with `session.shutdown`.

Handles are opaque. Never serialize or infer pointers. Stale handles must fail.

## JSON-RPC / MCP Framing

The daemon speaks JSON-RPC 2.0 over newline-delimited stdio.

Supported methods:

- `initialize`
- `tools/list`
- `tools/call`
- `ping`

The daemon redirects stdout to stderr before constructing the ares core so emulator device
diagnostics cannot corrupt the JSON-RPC stdout stream.

## Tool List

Session:

- `session.load_rom(rom, system?, bios?, base_dir?)`
- `session.info(session)`
- `session.reset(session)`
- `session.shutdown(session)`

Run:

- `run.step_frames(session, frames)`
- `run.status(session)`

Memory:

- `memory.list(session)`
- `memory.read(session, memory, offset, length)`
- `memory.write(session, memory, offset, data)`

CPU:

- `cpu.list(session)`
- `cpu.registers(session, cpu)`

32X device:

- `device.m32x_status(session)`

Breakpoints:

- `breakpoint.create(session, cpu, address)`
- `breakpoint.list(session)`
- `breakpoint.delete(session, breakpoint)`

Trace:

- `trace.enable(session, include_text?)`
- `trace.disable(session)`
- `trace.get(session, limit?)`
- `trace.clear(session)`

Code/data logging:

- `cdl.start(session)`
- `cdl.stop(session)`
- `cdl.status(session)`
- `cdl.clear(session)`
- `disasm.export(session, cpu?, format?, max_regions?, include_unknown?, path?)`

## Loading Software

Accepted `system` values:

- `32x`: 32X cartridge, no external BIOS needed.
- `mcd`: Mega CD / Sega CD disc, `bios` required.
- `32xcd`: 32X CD disc, `bios` required.

BIOS and media files are user-provided. They are not part of this repository. Do not copy,
commit, upload, or print private ROM/BIOS/CHD/CUE/BIN/ISO contents.

For scripts and examples, prefer environment variables:

- `ARES_FOR_AI_REPO`: repository root.
- `ARES_MCPD`: path to `ares-mcpd`.
- `ARES_MCD_BIOS`: Mega CD BIOS path.
- `ARES_MCD_CHD`: Mega CD / Sega CD CHD path.
- `ARES_32XCD_CHD`: 32X CD CHD path.

## Common Workflow

1. Start a new daemon process.
2. Call `initialize`.
3. Call `session.load_rom`.
4. Call `tools/list` if you need exact schemas.
5. Use `run.step_frames` to advance time.
6. Inspect memory, registers, trace, or CDL only between `run.step_frames` calls.
7. Call `session.shutdown`.

## Debugging

Breakpoint hits are returned from `run.step_frames` as `breakpoint_hit`. There are no
asynchronous push notifications. This matches the request/response model: the client that
advanced time receives the stop reason.

When an SH-2 breakpoint is active, the SH-2 recompiler is disabled so hooks run per
instruction. It is re-enabled when the last breakpoint is deleted, when the session shuts
down, and before loading a fresh session.

## Code/Data Logging

`cdl.start` and `cdl.stop` really enable and disable instruction/read hooks.

`disasm.export(format="json")` returns `ares.disassembly/1`, aligned with the
`exodus.disassembly/1` shape:

- flat address-sorted `regions`
- `confidence` as `observed` or `predicted`
- `analysis.counts`
- `totals.regions` separate from `totals.regions_returned`
- parser diagnostics under `parse`

ares adds `cpu` per region because 32X/CD systems are multi-CPU.

Do not claim unobserved code as observed. If a region was not executed or read, it is
unknown unless explicitly emitted as `kind: "unknown"` with `confidence: "predicted"`.

## Memory Model

`memory.list` returns flat debugger memory nodes. Important nodes include:

- `Cartridge ROM`
- `32X SDRAM`
- `32X DRAM`
- `32X CRAM`
- `CD PRAM`
- `CD WRAM`
- `CD BRAM`
- `CD PCM RAM`

These are debugger memories, not CPU bus views.

## Argument Validation

Every tool rejects undeclared arguments. Do not rely on defaults after a typo. If you pass
`framse` instead of `frames`, the daemon should return an error naming `framse`, suggesting
`frames`, and listing accepted arguments.

## Known Limits

- One active session per daemon process.
- No hidden stop for memory reads or writes.
- No bus watchpoint tools yet.
- No generic sub-frame step.
- No jump-table reconstruction, labels, or unobserved-code prediction yet.
- `ares-probe` always enables instruction trace.

## Public-Repo Hygiene

Before pushing public-facing changes, scan both the tree and history for:

- ROM, BIOS, CHD, CUE, BIN, ISO media.
- Private media-library paths.
- Credentials, keys, tokens, hostnames, or internal IP addresses.
- Trace logs that may contain private ROM names or local paths.

Keep [LICENSE](LICENSE) intact. Preserve upstream ares attribution and the `upstream`
remote relationship.
