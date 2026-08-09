#!/usr/bin/env python3
import argparse
import json
import subprocess
import sys
from pathlib import Path


class Reporter:
    def __init__(self) -> None:
        self.total = 0

    def ok(self, message: str) -> None:
        self.total += 1
        print(f"ok {self.total}: {message}", flush=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--daemon", required=True)
    parser.add_argument("--rom", required=True)
    parser.add_argument("--base-dir", required=True)
    parser.add_argument("--frames", type=int, default=2)
    parser.add_argument("--negative-control", action="store_true")
    args = parser.parse_args()
    report = Reporter()

    proc = subprocess.Popen(
        [args.daemon],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        bufsize=1,
    )

    next_id = 1

    def request(method, params=None):
        nonlocal next_id
        message = {"jsonrpc": "2.0", "id": next_id, "method": method}
        next_id += 1
        if params is not None:
            message["params"] = params
        assert proc.stdin is not None
        assert proc.stdout is not None
        proc.stdin.write(json.dumps(message) + "\n")
        proc.stdin.flush()
        line = proc.stdout.readline()
        if not line:
            stderr = proc.stderr.read() if proc.stderr else ""
            raise AssertionError(f"daemon closed stdout; stderr={stderr}")
        return json.loads(line)

    def call(name, arguments=None):
        response = request("tools/call", {"name": name, "arguments": arguments or {}})
        if "error" in response:
            raise AssertionError(response["error"])
        text = response["result"]["content"][0]["text"]
        return json.loads(text)

    try:
        init = request("initialize", {})
        assert init["result"]["serverInfo"]["name"] == "ares-mcpd"
        report.ok("initialized ares-mcpd")

        loaded = call(
            "session.load_rom",
            {"rom": args.rom, "system": "32x", "base_dir": args.base_dir},
        )
        session = loaded["session"]
        assert loaded["system"] == "Mega 32X"
        report.ok(f"loaded 32X ROM as {loaded['system']} session {session}")

        enabled = call("trace.enable", {"session": session})
        assert enabled["enabled"] >= 1
        assert enabled["structured"] is True
        assert enabled["include_text"] is False
        report.ok(f"enabled {enabled['enabled']} structured instruction tracer(s)")

        stepped = call("run.step_frames", {"session": session, "frames": args.frames})
        assert stepped["frames"] == args.frames
        report.ok(f"stepped {args.frames} frame(s)")

        cdl_started = call("cdl.start", {"session": session})
        assert cdl_started["active"] is True
        call("run.step_frames", {"session": session, "frames": args.frames})
        cdl_status = call("cdl.status", {"session": session})
        assert cdl_status["active"] is True
        assert cdl_status["code_bytes"] > 0
        assert any(cpu["code_bytes"] > 0 for cpu in cdl_status["cpus"])
        if args.negative_control:
            assert cdl_status["code_bytes"] == 0, "negative control: executed code bytes should not be zero"
        cdl_stopped = call("cdl.stop", {"session": session})
        assert cdl_stopped["active"] is False
        report.ok(f"logged code/data evidence: code={cdl_status['code_bytes']} data={cdl_status['data_bytes']}")

        graph = call("disasm.export", {"session": session, "format": "json", "max_regions": 20})
        assert graph["schema"] == "ares.disassembly/1"
        assert graph["analysis"]["counts"]["code"] == cdl_status["code_bytes"]
        assert graph["analysis"]["counts"]["data"] == cdl_status["data_bytes"]
        assert graph["totals"]["regions"] >= graph["totals"]["regions_returned"]
        assert graph["totals"]["regions_returned"] == len(graph["regions"])
        assert graph["parse"]["lines_skipped"] == 0
        assert graph["parse"]["sections_unknown"] == 0
        assert any(region["kind"] == "code" and region["confidence"] == "observed" for region in graph["regions"])
        report.ok(f"exported disassembly graph with {graph['totals']['regions']} region(s)")

        listing = call("disasm.export", {"session": session, "format": "text", "max_regions": 5})
        assert listing["format"] == "text"
        assert "schema ares.disassembly/1" in listing["listing"]
        assert "cpu kind confidence start end size" in listing["listing"]
        report.ok("exported text disassembly listing")

        memories = call("memory.list", {"session": session})["memories"]
        sdram = next(memory for memory in memories if memory["name"] == "32X SDRAM")
        cart_rom = next(memory for memory in memories if memory["name"] == "Cartridge ROM")
        assert sdram["size"] > 0
        report.ok(f"found {len(memories)} memory node(s), including 32X SDRAM and Cartridge ROM")

        read = call(
            "memory.read",
            {"session": session, "memory": sdram["handle"], "offset": 0, "length": 16},
        )
        assert len(read["data"]) == 32
        report.ok("read 16 bytes from 32X SDRAM")
        vectors = call(
            "memory.read",
            {"session": session, "memory": cart_rom["handle"], "offset": 0, "length": 8},
        )
        assert vectors["data"] == Path(args.rom).read_bytes()[:8].hex()
        report.ok("verified Cartridge ROM bytes match the ROM file")

        cpus = call("cpu.list", {"session": session})["cpus"]
        cpu_ids = {cpu["id"] for cpu in cpus}
        assert {"m68k", "sh2-master", "sh2-slave"}.issubset(cpu_ids)
        report.ok("listed m68k, sh2-master, and sh2-slave CPUs")
        for cpu in ("sh2-master", "sh2-slave"):
            registers = call("cpu.registers", {"session": session, "cpu": cpu})["registers"]
            by_name = {register["name"]: register for register in registers}
            assert "pc" in by_name and by_name["pc"]["display"].startswith("0x")
            assert "r0" in by_name
            report.ok(f"read registers for {cpu}, including pc and r0")

        breakpoint = call(
            "breakpoint.create",
            {"session": session, "cpu": "sh2-slave", "address": 0x18C},
        )
        hit = call("run.step_frames", {"session": session, "frames": args.frames})["breakpoint_hit"]
        assert hit and hit["handle"] == breakpoint["handle"]
        listed_breakpoints = call("breakpoint.list", {"session": session})["breakpoints"]
        assert listed_breakpoints and listed_breakpoints[0]["hit"] is True
        call("breakpoint.delete", {"session": session, "breakpoint": breakpoint["handle"]})
        report.ok(f"created, hit, listed, and deleted breakpoint {breakpoint['handle']}")

        trace = call("trace.get", {"session": session, "limit": 8})["lines"]
        assert trace
        assert any(line["component"] in {"CPU", "SHM", "SHS"} for line in trace)
        for line in trace:
            assert {"component", "cpu", "pc", "pc_hex", "cycle", "opcode", "width"}.issubset(line)
            assert line["pc_hex"].startswith("0x")
        report.ok(f"read back {len(trace)} trace line(s) with real CPU components")

        bad = request(
            "tools/call",
            {"name": "run.step_frames", "arguments": {"session": session, "framse": 1}},
        )
        assert "error" in bad
        message = bad["error"]["message"]
        assert "framse" in message and "frames" in message and "Accepted arguments" in message
        report.ok("rejected unknown tool argument with suggestion and accepted list")

        call("session.shutdown", {"session": session})
        report.ok("shut down session")
        print(f"verified {report.total} checks total", flush=True)
        return 0
    finally:
        if proc.stdin:
            proc.stdin.close()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
        if proc.returncode not in (0, None):
            stderr = proc.stderr.read() if proc.stderr else ""
            print(stderr, file=sys.stderr)


if __name__ == "__main__":
    raise SystemExit(main())
