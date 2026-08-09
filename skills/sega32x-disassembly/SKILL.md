---
name: sega32x-disassembly
description: 'Use ares-for-ai execution-guided code/data logging for 32X cartridge, Mega CD / Sega CD, and 32X CD reverse engineering. For pure 32X cartridge CDL, require a build with ares-for-ai PR #1 or later; published headless-mcp c98eceef0 has invalid pure-32X CDL due to a fork byte-read regression. Mark executed code bytes, data reads, export ares.disassembly/1 JSON, and produce text listings. Do NOT use for base Mega Drive / Genesis disassembly; use megadrive-disassembly on Exodus instead because it has Active Disassembly, jump-table recovery, and bus watchpoints for plain MD. Triggers on "32X disassembly", "32X code data", "Mega CD disassembly", "32X CD map", "separate code from data", "ares.disassembly", "CDL".'
---

# 32X/CD Code-Data Logging

Read `sega32x-emulator` first. This skill assumes its session model and the
`scripts/ares_client.py` helper.

## Routing

Use this skill for execution-guided code/data maps on:

- 32X cartridges, when using a build with ares-for-ai PR #1 or later.
- Mega CD / Sega CD discs.
- 32X CD discs.

Pure 32X cartridge CDL is valid only on PR #1 or a later build. Published `headless-mcp`
`c98eceef0` loads and exposes `Cartridge ROM`, registers, trace, and status, but its
pure-32X CDL is invalid because of a fork byte-read regression. This is not an upstream
ares limitation.

Do not use it for plain Mega Drive / Genesis ROMs. For base MD, use
`megadrive-disassembly` on Exodus; it has richer Active Disassembly, jump-table
reconstruction, and bus watchpoints. ares-for-ai exists for the 32X/CD cases where there
is no better agent-drivable alternative.

## Workflow

```python
from ares_client import Ares

rom = "/tmp/ares-generated-minimal.32x"

with Ares() as ares:
    loaded = ares.load_rom(rom, system="32x")
    ares.tool("cdl.start")
    ares.tool("run.step_frames", frames=10)
    status = ares.tool("cdl.status")
    ares.tool("cdl.stop")
    graph = ares.tool("disasm.export", format="json", max_regions=6)
    text = ares.tool("disasm.export", format="text", max_regions=3)
    print("loaded", loaded["system"], loaded["game"])
    print("cdl", status["code_bytes"], status["data_bytes"])
    print("schema", graph["schema"])
    print("regions", graph["totals"]["regions"], graph["totals"]["regions_returned"])
    print("counts", graph["analysis"]["counts"]["code"], graph["analysis"]["counts"]["data"])
    print("first_region", graph["regions"][0]["cpu"], graph["regions"][0]["kind"], graph["regions"][0]["confidence"])
    print("listing_header", text["listing"].splitlines()[3])
```

Executed stdout with the generated test ROM:

```text
loaded Mega 32X ares-generated-minimal
cdl 284 154
schema ares.disassembly/1
regions 21 6
counts 284 154
first_region m68k data observed
listing_header cpu kind confidence start end size
```

ares device diagnostics can appear on stderr; do not parse stderr as MCP output.

## Exporting Files

Use `path` when the region list may be large. `max_regions` caps only the inline
`regions` array returned over MCP; the file receives the full export.

```python
from pathlib import Path
from ares_client import Ares

rom = "/tmp/ares-generated-minimal.32x"
json_path = "/tmp/ares-skill-disassembly.json"
text_path = "/tmp/ares-skill-disassembly.txt"

with Ares() as ares:
    ares.load_rom(rom, system="32x")
    ares.tool("cdl.start")
    ares.tool("run.step_frames", frames=10)
    ares.tool("cdl.stop")
    graph = ares.tool("disasm.export", format="json", max_regions=4, path=json_path)
    listing = ares.tool("disasm.export", format="text", max_regions=4, path=text_path)
    print("json_returned", graph["totals"]["regions_returned"], "total", graph["totals"]["regions"], "path", graph["path"])
    print("json_file_exists", Path(json_path).exists())
    print("text_returned", listing["regions_returned"], "total", listing["regions"], "path", listing["path"])
    print("text_file_header", Path(text_path).read_text().splitlines()[0])
```

Executed stdout:

```text
json_returned 4 total 21 path /tmp/ares-skill-disassembly.json
json_file_exists True
text_returned 4 total 21 path /tmp/ares-skill-disassembly.txt
text_file_header schema ares.disassembly/1
```

## JSON Schema

`disasm.export(format="json")` returns `ares.disassembly/1`, intentionally aligned with
Exodus's `exodus.disassembly/1`:

- `regions` is a flat, address-sorted array.
- `confidence` is `observed` or `predicted`, not a percentage.
- `analysis.counts` reports code/data byte counts.
- `totals.regions` and `totals.regions_returned` are separate because inline output can
  be truncated.
- `parse.lines_skipped` and `parse.sections_unknown` are always present and should be 0.

ares-specific extensions:

- Each region has `cpu` because 32X/CD systems have multiple CPUs.
- `jump_tables` and `labels` are present but empty in this phase.
- `unknown` regions are emitted only when `include_unknown=1`; these are gaps inside the
  observed range and use `confidence: "predicted"`.

For single-CPU consumers, pass `cpu="m68k"`, `cpu="mcd-m68k"`, `cpu="sh2-master"`, or
`cpu="sh2-slave"`.

## Interpreting Results

`cdl.start` and `cdl.stop` really enable and disable instruction/read hooks. `cdl.clear`
clears the accumulated map; `cdl.status` reports current byte counts without exporting
regions.

Code means the CPU actually executed those bytes. Data means the CPU read those bytes and
they were not also observed as code. Code wins over data if both happen at the same byte.

For SH-2, instruction width is fixed at 2 bytes. For 68000, ares observes only PCs, so
the logger marks the opcode word and fills short sequential gaps from the next observed
PC. Long branches do not cause speculative range filling.

Coverage is workload-dependent. If 60 and 900 frames produce identical counts, the
machine probably stayed in a tight loop or boot wait; do not present that as a complete
map.

Pure-32X cartridge acceptance evidence for ares-for-ai PR #1:

- After Burner Complete exits the loop and grows from 60 frames
  `code=3042,data=2398591` to 900 frames `code=23194,data=2568633`.
- Doom exits the loop and moves from 60-frame PC `0x880836/0x88083e` to 900-frame PC
  `0x8832a2/0x8832a8`.
- Knuckles' Chaotix exits the loop at `0x8818a4/0x8818aa`.
- Virtua Racing Deluxe exits the loop through `0x8813ee..0x881424`.
- Cosmic Carnage exits the loop at `0x980c60/0x980c62` in another bank window.

The PR fixes the fork regression by converting `m32x.readInternal(...).byte(n)` from a
`DynamicBitRange` proxy to `u32` immediately in SH-2 byte-read instrumentation.

## Validated Media

Do not commit, copy, upload, or embed private ROMs, BIOS files, or CHDs. User-provided
media can be passed through explicit paths or environment variables:

- `ARES_MCD_BIOS`: Mega CD BIOS image.
- `ARES_MCD_CHD`: Mega CD / Sega CD CHD image.
- `ARES_32XCD_CHD`: 32X CD CHD image.

Mega CD and 32X CD loaded with BIOS, stepped 60 frames, returned memory nodes, generated
CDL counts, exported `ares.disassembly/1`, and produced structured trace.

Known bad build: published `headless-mcp` `c98eceef0` has invalid pure-32X cartridge CDL
because of the fork byte-read regression. Use PR #1 or later for cartridge CDL.

## Limits

- No jump-table reconstruction yet.
- No unobserved code prediction yet.
- No labels yet.
- No bus watchpoints yet.
- Multi-CPU exports are an ares extension over the Exodus schema; pass `cpu` for a
  single linear CPU map.
