"""Minimal MCP client for ares-mcpd.

The daemon speaks JSON-RPC 2.0 over newline-delimited JSON on stdio. This wraps the
framing and the initialize handshake so callers can just name a tool and pass keyword
arguments.

    from ares_client import Ares

    with Ares() as ares:
        ares.load_rom("/abs/path/game.32x", system="32x")
        ares.tool("run.step_frames", frames=2)
        print(ares.tool("cpu.registers", cpu="sh2-master")["registers"])

Errors from a tool are raised as AresToolError carrying the daemon's own message.
"""

import json
import os
import shutil
import subprocess
import tempfile


DEFAULT_REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))


class AresToolError(RuntimeError):
    """A tool returned an error result. The message is the daemon's own."""


class Ares:
    def __init__(self, repo=DEFAULT_REPO, daemon=None, timeout=600, base_dir=None):
        """base_dir is the private per-session directory used for firmware state and saves.

        ares cores use global singletons, so this client starts one daemon and one
        session per process. Use separate Ares instances for concurrent runs and let the
        default temporary base_dir keep their on-disk state isolated.
        """
        self.repo = os.environ.get("ARES_FOR_AI_REPO", repo)
        self.daemon = daemon or os.environ.get("ARES_MCPD") or os.path.join(self.repo, "build", "host", "ares-mcpd")
        self.timeout = timeout
        self._owns_base_dir = base_dir is None
        self.base_dir = base_dir or tempfile.mkdtemp(prefix="ares-mcpd-")
        self._next_id = 0
        self._process = None
        self.session = None

    def __enter__(self):
        self.start()
        return self

    def __exit__(self, *_):
        self.close()

    def start(self):
        if not os.path.exists(self.daemon):
            raise FileNotFoundError(
                "{} not found. Build it with:\n"
                "  cd {} && cmake -B build -G Ninja -DARES_CORES=md -DARES_SKIP_DEPS=ON "
                "-DARES_BUILD_LOCAL=OFF && ninja -C build -j2".format(self.daemon, self.repo)
            )
        self._process = subprocess.Popen(
            [self.daemon],
            cwd=self.repo,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=None,
            text=True,
            bufsize=1,
        )
        self._request("initialize", {
            "protocolVersion": "2024-11-05",
            "capabilities": {},
            "clientInfo": {"name": "ares_client", "version": "1"},
        })

    def close(self):
        if self._process is None:
            return
        try:
            if self.session is not None:
                try:
                    self.tool("session.shutdown")
                except Exception:
                    pass
            self._process.stdin.close()
            self._process.wait(timeout=30)
        except Exception:
            self._process.kill()
        finally:
            self._process = None
            self.session = None
            if self._owns_base_dir:
                shutil.rmtree(self.base_dir, ignore_errors=True)

    def _request(self, method, params=None):
        self._next_id += 1
        request_id = self._next_id
        self._process.stdin.write(json.dumps({
            "jsonrpc": "2.0", "id": request_id, "method": method, "params": params or {},
        }) + "\n")
        self._process.stdin.flush()
        while True:
            line = self._process.stdout.readline()
            if not line:
                raise RuntimeError("ares-mcpd closed the connection; check its stderr")
            line = line.strip()
            if not line:
                continue
            try:
                message = json.loads(line)
            except ValueError:
                raise RuntimeError("unparseable line on stdout: {!r}".format(line[:200]))
            if message.get("id") == request_id:
                return message

    def tools(self):
        """Every tool with its description and parameter schema."""
        return self._request("tools/list")["result"]["tools"]

    def load_rom(self, rom, system=None, bios=None, base_dir=None):
        arguments = {"rom": rom, "base_dir": base_dir or self.base_dir}
        if system is not None:
            arguments["system"] = system
        if bios is not None:
            arguments["bios"] = bios
        result = self.tool("session.load_rom", **arguments)
        self.session = result["session"]
        return result

    def tool(self, name, /, **arguments):
        """Call a tool. Returns the parsed result, or raises AresToolError."""
        if self.session is not None and "session" not in arguments and not name.startswith("session.load_rom"):
            arguments["session"] = self.session
        message = self._request("tools/call", {"name": name, "arguments": arguments})
        if "error" in message:
            raise AresToolError("{}: {}".format(name, message["error"].get("message", message["error"])))
        result = message["result"]
        text = result["content"][0]["text"] if result.get("content") else ""
        parsed = json.loads(text) if text.strip().startswith(("{", "[")) else text
        if result.get("isError"):
            detail = parsed.get("error", parsed) if isinstance(parsed, dict) else parsed
            raise AresToolError("{}: {}".format(name, detail))
        if name == "session.shutdown":
            self.session = None
        return parsed
