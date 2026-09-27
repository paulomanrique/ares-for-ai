#include "headless-host.hpp"
#include "md-debug-access.hpp"

#include <nall/string/markup/json.hpp>
#include <nall/gdb/server.hpp>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

using ares::headless::HeadlessHost;
using ares::headless::LoadOptions;

namespace {

struct StdoutRedirect {
  FILE* json = nullptr;

  StdoutRedirect() {
    int fd = dup(STDOUT_FILENO);
    if(fd < 0) throw std::runtime_error("dup(stdout) failed");
    if(dup2(STDERR_FILENO, STDOUT_FILENO) < 0) throw std::runtime_error("redirect stdout to stderr failed");
    json = fdopen(fd, "w");
    if(!json) throw std::runtime_error("fdopen(saved stdout) failed");
    setvbuf(json, nullptr, _IOLBF, 0);
  }

  ~StdoutRedirect() {
    if(json) fclose(json);
  }
};

auto jsonEscape(const std::string& input) -> std::string {
  std::string output;
  output.reserve(input.size() + 8);
  for(unsigned char ch : input) {
    switch(ch) {
    case '"': output += "\\\""; break;
    case '\\': output += "\\\\"; break;
    case '\b': output += "\\b"; break;
    case '\f': output += "\\f"; break;
    case '\n': output += "\\n"; break;
    case '\r': output += "\\r"; break;
    case '\t': output += "\\t"; break;
    default:
      if(ch < 0x20) {
        char buffer[7];
        std::snprintf(buffer, sizeof(buffer), "\\u%04x", ch);
        output += buffer;
      } else {
        output += (char)ch;
      }
    }
  }
  return output;
}

auto q(const std::string& value) -> std::string {
  return "\"" + jsonEscape(value) + "\"";
}

auto isIntegerLiteral(const std::string& value) -> bool {
  if(value.empty()) return false;
  size_t index = value[0] == '-' ? 1 : 0;
  if(index == value.size()) return false;
  for(; index < value.size(); ++index) if(!std::isdigit((unsigned char)value[index])) return false;
  return true;
}

auto nodeValue(nall::Markup::Node node) -> std::string {
  return std::string{node.value()};
}

auto idJson(nall::Markup::Node request) -> std::string {
  auto id = request["id"];
  if(!id) return "null";
  auto value = nodeValue(id);
  if(value == "null" || value == "true" || value == "false" || isIntegerLiteral(value)) return value;
  return q(value);
}

auto children(nall::Markup::Node node) -> std::vector<nall::Markup::Node> {
  std::vector<nall::Markup::Node> result;
  for(auto child : node) result.push_back(child);
  return result;
}

auto objectFieldNames(nall::Markup::Node object) -> std::set<std::string> {
  std::set<std::string> result;
  for(auto child : object) result.insert(std::string{child.name()});
  return result;
}

auto levenshtein(const std::string& a, const std::string& b) -> size_t {
  std::vector<size_t> previous(b.size() + 1), current(b.size() + 1);
  for(size_t i = 0; i <= b.size(); ++i) previous[i] = i;
  for(size_t i = 1; i <= a.size(); ++i) {
    current[0] = i;
    for(size_t j = 1; j <= b.size(); ++j) {
      auto cost = a[i - 1] == b[j - 1] ? 0 : 1;
      current[j] = std::min({previous[j] + 1, current[j - 1] + 1, previous[j - 1] + cost});
    }
    previous.swap(current);
  }
  return previous[b.size()];
}

auto joinNames(const std::set<std::string>& names) -> std::string {
  std::string joined;
  for(auto& name : names) {
    if(!joined.empty()) joined += ", ";
    joined += name;
  }
  return joined;
}

enum class ArgType { String, UInt, HexString };

struct ArgSpec {
  std::string name;
  ArgType type;
  bool required = false;
};

struct ToolSpec {
  std::string name;
  std::vector<ArgSpec> args;
};

const std::vector<ToolSpec> toolSpecs = {
  {"session.load_rom", {{"rom", ArgType::String, true}, {"system", ArgType::String, false}, {"bios", ArgType::String, false}, {"base_dir", ArgType::String, false}}},
  {"session.info", {{"session", ArgType::String, true}}},
  {"session.reset", {{"session", ArgType::String, true}}},
  {"session.shutdown", {{"session", ArgType::String, true}}},
  {"media.eject", {{"session", ArgType::String, true}}},
  {"media.insert", {{"session", ArgType::String, true}, {"rom", ArgType::String, true}}},
  {"media.status", {{"session", ArgType::String, true}}},
  {"video.capture", {{"session", ArgType::String, true}, {"path", ArgType::String, true}}},
  {"input.list", {{"session", ArgType::String, true}}},
  {"logpoint.set", {{"session", ArgType::String, true}, {"cpu", ArgType::String, true}, {"addresses", ArgType::String, true}}},
  {"logpoint.get", {{"session", ArgType::String, true}, {"limit", ArgType::UInt, false}}},
  {"input.set", {{"session", ArgType::String, true}, {"path", ArgType::String, true}, {"value", ArgType::UInt, true}}},
  {"run.step_frames", {{"session", ArgType::String, true}, {"frames", ArgType::UInt, true}}},
  {"run.status", {{"session", ArgType::String, true}}},
  {"memory.list", {{"session", ArgType::String, true}}},
  {"memory.read", {{"session", ArgType::String, true}, {"memory", ArgType::String, true}, {"offset", ArgType::UInt, true}, {"length", ArgType::UInt, true}}},
  {"memory.write", {{"session", ArgType::String, true}, {"memory", ArgType::String, true}, {"offset", ArgType::UInt, true}, {"data", ArgType::HexString, true}}},
  {"cpu.list", {{"session", ArgType::String, true}}},
  {"cpu.registers", {{"session", ArgType::String, true}, {"cpu", ArgType::String, true}}},
  {"device.m32x_status", {{"session", ArgType::String, true}}},
  {"breakpoint.create", {{"session", ArgType::String, true}, {"cpu", ArgType::String, true}, {"address", ArgType::UInt, true}}},
  {"breakpoint.list", {{"session", ArgType::String, true}}},
  {"breakpoint.delete", {{"session", ArgType::String, true}, {"breakpoint", ArgType::String, true}}},
  {"trace.enable", {{"session", ArgType::String, true}, {"include_text", ArgType::UInt, false}}},
  {"trace.disable", {{"session", ArgType::String, true}}},
  {"trace.get", {{"session", ArgType::String, true}, {"limit", ArgType::UInt, false}}},
  {"trace.clear", {{"session", ArgType::String, true}}},
  {"cdl.start", {{"session", ArgType::String, true}}},
  {"cdl.stop", {{"session", ArgType::String, true}}},
  {"cdl.status", {{"session", ArgType::String, true}}},
  {"cdl.clear", {{"session", ArgType::String, true}}},
  {"disasm.export", {{"session", ArgType::String, true}, {"cpu", ArgType::String, false}, {"format", ArgType::String, false}, {"max_regions", ArgType::UInt, false}, {"include_unknown", ArgType::UInt, false}, {"path", ArgType::String, false}}},
};

auto findTool(const std::string& name) -> const ToolSpec* {
  for(auto& tool : toolSpecs) if(tool.name == name) return &tool;
  return nullptr;
}

auto argNode(nall::Markup::Node args, const std::string& name) -> nall::Markup::Node {
  return args[name.c_str()];
}

auto parseUInt(nall::Markup::Node args, const std::string& name, uint64_t fallback = 0) -> uint64_t {
  auto node = argNode(args, name);
  if(!node) return fallback;
  auto value = nodeValue(node);
  if(!isIntegerLiteral(value) || value[0] == '-') throw std::runtime_error("argument '" + name + "' must be an unsigned integer");
  errno = 0;
  char* end = nullptr;
  auto parsed = std::strtoull(value.c_str(), &end, 10);
  if(errno || !end || *end) throw std::runtime_error("argument '" + name + "' is out of range");
  return parsed;
}

auto parseString(nall::Markup::Node args, const std::string& name, const std::string& fallback = {}) -> std::string {
  auto node = argNode(args, name);
  if(!node) return fallback;
  if(node.size()) throw std::runtime_error("argument '" + name + "' must be a string");
  return nodeValue(node);
}

auto fromHexDigit(char ch) -> uint8_t {
  if(ch >= '0' && ch <= '9') return ch - '0';
  if(ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
  if(ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
  throw std::runtime_error("hex string contains a non-hex character");
}

auto parseHexBytes(const std::string& hex) -> std::vector<uint8_t> {
  std::string compact;
  for(char ch : hex) if(!std::isspace((unsigned char)ch)) compact += ch;
  if(compact.size() % 2) throw std::runtime_error("hex string length must be even");
  std::vector<uint8_t> bytes;
  bytes.reserve(compact.size() / 2);
  for(size_t index = 0; index < compact.size(); index += 2) {
    bytes.push_back((fromHexDigit(compact[index]) << 4) | fromHexDigit(compact[index + 1]));
  }
  return bytes;
}

auto toHex(const std::vector<uint8_t>& bytes) -> std::string {
  static constexpr char digits[] = "0123456789abcdef";
  std::string hex;
  hex.reserve(bytes.size() * 2);
  for(auto byte : bytes) {
    hex.push_back(digits[byte >> 4]);
    hex.push_back(digits[byte & 15]);
  }
  return hex;
}

auto validateArguments(const ToolSpec& spec, nall::Markup::Node args) -> void {
  std::set<std::string> accepted;
  for(auto& arg : spec.args) accepted.insert(arg.name);

  for(auto child : args) {
    auto name = std::string{child.name()};
    if(accepted.contains(name)) continue;
    std::string nearest;
    size_t best = std::numeric_limits<size_t>::max();
    for(auto& acceptedName : accepted) {
      auto distance = levenshtein(name, acceptedName);
      if(distance < best) best = distance, nearest = acceptedName;
    }
    throw std::runtime_error("unexpected argument '" + name + "' for tool '" + spec.name + "'. Did you mean '" + nearest + "'? Accepted arguments: " + joinNames(accepted));
  }

  for(auto& arg : spec.args) {
    auto node = argNode(args, arg.name);
    if(arg.required && !node) throw std::runtime_error("missing required argument '" + arg.name + "' for tool '" + spec.name + "'");
    if(!node) continue;
    if(arg.type == ArgType::UInt) (void)parseUInt(args, arg.name);
    if(arg.type == ArgType::String) (void)parseString(args, arg.name);
    if(arg.type == ArgType::HexString) (void)parseHexBytes(parseString(args, arg.name));
  }
}

struct Session {
  std::string handle;
  std::string baseDirectory;
  HeadlessHost host;
  bool running = false;
};

struct MemoryHandle {
  std::string session;
  ares::Node::Debugger::Memory memory;
};

struct BreakpointHandle {
  std::string handle;
  std::string session;
  std::string cpu;
  uint64_t address = 0;
  uint64_t encodedAddress = 0;
};

class Daemon {
public:
  auto dispatch(nall::Markup::Node request) -> std::string {
    auto method = nodeValue(request["method"]);
    auto params = request["params"];
    if(method == "initialize") return initialize();
    if(method == "ping") return "{}";
    if(method == "tools/list") return toolsList();
    if(method == "tools/call") return toolsCall(params);
    throw std::runtime_error("unknown method: " + method);
  }

private:
  uint64_t nextHandle = 1;
  std::map<std::string, std::unique_ptr<Session>> sessions;
  std::map<std::string, MemoryHandle> memories;
  std::map<std::string, BreakpointHandle> breakpoints;

  auto newHandle(const char* prefix) -> std::string {
    return std::string{prefix} + std::to_string(nextHandle++);
  }

  auto initialize() -> std::string {
    return "{\"protocolVersion\":\"2024-11-05\",\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"ares-mcpd\",\"version\":\"0.1.0\"}}";
  }

  auto toolsList() -> std::string {
    std::string tools = "{\"tools\":[";
    for(size_t index = 0; index < toolSpecs.size(); ++index) {
      auto& spec = toolSpecs[index];
      if(index) tools += ",";
      tools += "{\"name\":" + q(spec.name) + ",\"inputSchema\":{\"type\":\"object\",\"properties\":{";
      for(size_t argIndex = 0; argIndex < spec.args.size(); ++argIndex) {
        auto& arg = spec.args[argIndex];
        if(argIndex) tools += ",";
        tools += q(arg.name) + ":{\"type\":";
        tools += arg.type == ArgType::UInt ? "\"integer\"" : "\"string\"";
        tools += "}";
      }
      tools += "},\"required\":[";
      bool first = true;
      for(auto& arg : spec.args) {
        if(!arg.required) continue;
        if(!first) tools += ",";
        first = false;
        tools += q(arg.name);
      }
      tools += "],\"additionalProperties\":false}}";
    }
    tools += "]}";
    return tools;
  }

  auto toolsCall(nall::Markup::Node params) -> std::string {
    auto allowed = std::set<std::string>{"name", "arguments"};
    for(auto name : objectFieldNames(params)) {
      if(!allowed.contains(name)) throw std::runtime_error("unexpected tools/call param '" + name + "'. Accepted params: arguments, name");
    }
    auto name = parseString(params, "name");
    auto arguments = params["arguments"];
    if(!arguments) arguments = nall::Markup::Node{"arguments"};
    auto spec = findTool(name);
    if(!spec) throw std::runtime_error("unknown tool: " + name);
    validateArguments(*spec, arguments);

    auto result = callTool(name, arguments);
    return "{\"content\":[{\"type\":\"text\",\"text\":" + q(result) + "}]}";
  }

  auto requireSession(const std::string& handle) -> Session& {
    auto found = sessions.find(handle);
    if(found == sessions.end()) throw std::runtime_error("invalid or stale session handle: " + handle);
    return *found->second;
  }

  auto requireMemory(const std::string& sessionHandle, const std::string& memoryHandle) -> ares::Node::Debugger::Memory {
    auto found = memories.find(memoryHandle);
    if(found == memories.end() || found->second.session != sessionHandle || !found->second.memory) {
      throw std::runtime_error("invalid or stale memory handle: " + memoryHandle);
    }
    requireSession(sessionHandle);
    return found->second.memory;
  }

  auto callTool(const std::string& name, nall::Markup::Node args) -> std::string {
    if(name == "session.load_rom") return sessionLoadRom(args);
    auto sessionHandle = parseString(args, "session");
    auto& session = requireSession(sessionHandle);
    if(name == "session.info") return sessionInfo(session);
    if(name == "session.reset") {
      session.host.reset();
      nall::GDB::server.resume();
      return "{\"ok\":true}";
    }
    if(name == "session.shutdown") {
      session.host.unload();
      sessions.erase(sessionHandle);
      breakpoints.clear();
      nall::GDB::server.reset();
      ares::headless::mddebug::setSh2Recompiler(true);
      return "{\"ok\":true}";
    }
    if(name == "media.eject") {
      if(session.running) throw std::runtime_error("session is running; stop stepping before ejecting media");
      session.host.ejectDisc();
      return "{\"ok\":true,\"inserted\":false}";
    }
    if(name == "media.insert") {
      if(session.running) throw std::runtime_error("session is running; stop stepping before inserting media");
      auto rom = parseString(args, "rom");
      session.host.insertDisc(rom);
      return "{\"ok\":true,\"inserted\":true,\"game\":" + q(session.host.gameName()) + "}";
    }
    if(name == "media.status") {
      return "{\"inserted\":" + std::string(session.host.discInserted() ? "true" : "false") + "}";
    }
    if(name == "video.capture") {
      if(session.running) throw std::runtime_error("session is running; stop stepping before capturing video");
      auto path = parseString(args, "path");
      auto frame = session.host.saveVideoFrame(path);
      return "{\"path\":" + q(path)
        + ",\"width\":" + std::to_string(frame.width)
        + ",\"height\":" + std::to_string(frame.height) + "}";
    }
    if(name == "input.list") {
      auto paths = session.host.inputPaths();
      std::string output = "{\"inputs\":[";
      for(size_t index = 0; index < paths.size(); ++index) {
        if(index) output += ",";
        output += q(paths[index]);
      }
      return output + "]}";
    }
    if(name == "logpoint.set") {
      //one set at a time: z80, sh2-master or sh2-slave (the others cleared)
      auto cpu = parseString(args, "cpu");
      std::vector<uint32_t> addresses;
      std::string list = parseString(args, "addresses");
      size_t start = 0;
      while(start < list.size()) {
        auto end = list.find(',', start);
        if(end == std::string::npos) end = list.size();
        auto item = list.substr(start, end - start);
        if(!item.empty()) addresses.push_back((uint32_t)std::stoul(item, nullptr, 0));
        start = end + 1;
      }
      if(cpu == "z80") {
        std::vector<uint16_t> z80;
        for(auto a : addresses) z80.push_back((uint16_t)a);
        session.host.setSh2Logpoints(0, {});
        session.host.setZ80Logpoints(z80);
      } else if(cpu == "sh2-master" || cpu == "sh2-slave") {
        session.host.setZ80Logpoints({});
        session.host.setSh2Logpoints(cpu == "sh2-master" ? 1 : 2, addresses);
      } else {
        throw std::runtime_error("logpoints are available for cpu z80, sh2-master and sh2-slave");
      }
      return "{\"ok\":true,\"count\":" + std::to_string(addresses.size()) + "}";
    }
    if(name == "logpoint.get") {
      auto limit = parseUInt(args, "limit", 100000);
      std::string output = "{\"records\":[";
      if(session.host.sh2LogSize()) {
        auto records = session.host.takeSh2Log((size_t)limit);
        for(size_t index = 0; index < records.size(); ++index) {
          auto& r = records[index];
          if(index) output += ",";
          output += "[" + std::to_string(r.frame) + "," + std::to_string(r.cycle) + "," + std::to_string(r.pc);
          for(uint32_t k = 0; k < 16; k++) output += "," + std::to_string(r.r[k]);
          output += "]";
        }
        output += "],\"fields\":[\"frame\",\"cycle\",\"pc\"";
        for(uint32_t k = 0; k < 16; k++) output += ",\"r" + std::to_string(k) + "\"";
        output += "],\"remaining\":" + std::to_string(session.host.sh2LogSize()) + "}";
        return output;
      }
      auto records = session.host.takeZ80Log((size_t)limit);
      for(size_t index = 0; index < records.size(); ++index) {
        auto& r = records[index];
        if(index) output += ",";
        output += "[" + std::to_string(r.frame) + "," + std::to_string(r.cycle) + "," + std::to_string(r.pc)
          + "," + std::to_string(r.af) + "," + std::to_string(r.bc) + "," + std::to_string(r.de) + "," + std::to_string(r.hl)
          + "," + std::to_string(r.ix) + "," + std::to_string(r.iy) + "," + std::to_string(r.sp) + "]";
      }
      output += "],\"fields\":[\"frame\",\"cycle\",\"pc\",\"af\",\"bc\",\"de\",\"hl\",\"ix\",\"iy\",\"sp\"],\"remaining\":" + std::to_string(session.host.z80LogSize()) + "}";
      return output;
    }
    if(name == "input.set") {
      auto path = parseString(args, "path");
      auto value = parseUInt(args, "value");
      if(value > std::numeric_limits<int64_t>::max()) throw std::runtime_error("input value is too large");
      session.host.setInput(path, (int64_t)value);
      return "{\"ok\":true,\"path\":" + q(path) + ",\"value\":" + std::to_string(value) + "}";
    }
    if(name == "run.step_frames") {
      auto frames = parseUInt(args, "frames");
      if(frames > std::numeric_limits<uint32_t>::max()) throw std::runtime_error("frames is too large");
      session.running = true;
      try {
        session.host.stepFrames((uint32_t)frames);
      } catch(...) {
        session.running = false;
        throw;
      }
      session.running = false;
      return "{\"frames\":" + std::to_string(session.host.frameCount()) + ",\"breakpoint_hit\":" + breakpointHitJson(session.handle) + "}";
    }
    if(name == "run.status") {
      return "{\"running\":" + std::string(session.running ? "true" : "false") + ",\"frames\":" + std::to_string(session.host.frameCount()) + "}";
    }
    if(name == "memory.list") return memoryList(session);
    if(name == "memory.read") return memoryRead(args, session);
    if(name == "memory.write") return memoryWrite(args, session);
    if(name == "cpu.list") return cpuList();
    if(name == "cpu.registers") return cpuRegisters(parseString(args, "cpu"));
    if(name == "device.m32x_status") return m32xStatus();
    if(name == "breakpoint.create") return breakpointCreate(args, session);
    if(name == "breakpoint.list") return breakpointList(session);
    if(name == "breakpoint.delete") return breakpointDelete(args, session);
    if(name == "trace.enable") {
      auto includeText = parseUInt(args, "include_text", 0) != 0;
      return "{\"enabled\":" + std::to_string(session.host.enableInstructionTrace(includeText))
        + ",\"structured\":true,\"include_text\":" + std::string(includeText ? "true" : "false") + "}";
    }
    if(name == "trace.disable") return "{\"disabled\":" + std::to_string(session.host.disableInstructionTrace()) + "}";
    if(name == "trace.get") return traceGet(args, session);
    if(name == "trace.clear") {
      session.host.clearTrace();
      return "{\"ok\":true}";
    }
    if(name == "cdl.start") {
      session.host.startCodeDataLog();
      return cdlStatus(session);
    }
    if(name == "cdl.stop") {
      session.host.stopCodeDataLog();
      return cdlStatus(session);
    }
    if(name == "cdl.status") return cdlStatus(session);
    if(name == "cdl.clear") {
      session.host.clearCodeDataLog();
      return cdlStatus(session);
    }
    if(name == "disasm.export") return disasmExport(args, session);
    throw std::runtime_error("unimplemented tool: " + name);
  }

  auto sessionLoadRom(nall::Markup::Node args) -> std::string {
    if(!sessions.empty()) {
      throw std::runtime_error("this daemon supports one active ares core; start another ares-mcpd process for concurrent sessions");
    }

    breakpoints.clear();
    nall::GDB::server.reset();
    ares::headless::mddebug::setSh2Recompiler(true);

    auto session = std::make_unique<Session>();
    session->handle = newHandle("s");
    session->baseDirectory = parseString(args, "base_dir");
    if(session->baseDirectory.empty()) {
      session->baseDirectory = (std::filesystem::temp_directory_path() / ("ares-mcpd-" + std::to_string(getpid()) + "-" + session->handle)).string();
    }

    LoadOptions options;
    options.romPath = parseString(args, "rom");
    options.biosPath = parseString(args, "bios");
    options.baseDirectory = session->baseDirectory;
    auto systemName = parseString(args, "system");
    if(systemName.empty()) {
      options.system = ares::headless::inferSystemKind(options.romPath);
    } else if(auto system = ares::headless::parseSystemKind(systemName)) {
      options.system = *system;
    } else {
      throw std::runtime_error("unknown system: " + systemName);
    }

    session->host.load(options);
    auto response = "{\"session\":" + q(session->handle) + ",\"system\":" + q(session->host.systemName()) + ",\"game\":" + q(session->host.gameName()) + ",\"base_dir\":" + q(session->baseDirectory) + "}";
    sessions.emplace(session->handle, std::move(session));
    return response;
  }

  auto sessionInfo(Session& session) -> std::string {
    return "{\"session\":" + q(session.handle) + ",\"system\":" + q(session.host.systemName()) + ",\"game\":" + q(session.host.gameName()) + ",\"frames\":" + std::to_string(session.host.frameCount()) + ",\"base_dir\":" + q(session.baseDirectory) + "}";
  }

  auto memoryList(Session& session) -> std::string {
    std::string output = "{\"memories\":[";
    bool first = true;
    auto infos = session.host.memories();
    auto nodes = ares::Node::enumerate<ares::Node::Debugger::Memory>(session.host.rootNode());
    for(size_t index = 0; index < nodes.size(); ++index) {
      auto handle = newHandle("m");
      memories[handle] = {session.handle, nodes[index]};
      if(!first) output += ",";
      first = false;
      output += "{\"handle\":" + q(handle) + ",\"name\":" + q(infos[index].name) + ",\"size\":" + std::to_string(infos[index].size) + ",\"identity\":" + q(infos[index].identity) + "}";
    }
    output += "]}";
    return output;
  }

  auto memoryRead(nall::Markup::Node args, Session& session) -> std::string {
    if(session.running) throw std::runtime_error("session is running; stop stepping before reading memory");
    auto memory = requireMemory(session.handle, parseString(args, "memory"));
    auto offset = parseUInt(args, "offset");
    auto length = parseUInt(args, "length");
    if(offset > memory->size() || length > memory->size() - offset) throw std::runtime_error("memory read range is out of bounds");
    std::vector<uint8_t> bytes;
    bytes.reserve((size_t)length);
    for(uint64_t index = 0; index < length; ++index) bytes.push_back(memory->read((uint32_t)(offset + index)));
    return "{\"data\":" + q(toHex(bytes)) + ",\"offset\":" + std::to_string(offset) + ",\"length\":" + std::to_string(length) + "}";
  }

  auto memoryWrite(nall::Markup::Node args, Session& session) -> std::string {
    if(session.running) throw std::runtime_error("session is running; stop stepping before writing memory");
    auto memory = requireMemory(session.handle, parseString(args, "memory"));
    auto offset = parseUInt(args, "offset");
    auto bytes = parseHexBytes(parseString(args, "data"));
    if(offset > memory->size() || bytes.size() > memory->size() - offset) throw std::runtime_error("memory write range is out of bounds");
    for(size_t index = 0; index < bytes.size(); ++index) memory->write((uint32_t)(offset + index), bytes[index]);
    return "{\"ok\":true,\"written\":" + std::to_string(bytes.size()) + "}";
  }

  auto cpuList() -> std::string {
    auto cpus = ares::headless::mddebug::listCpus();
    std::string output = "{\"cpus\":[";
    for(size_t index = 0; index < cpus.size(); ++index) {
      if(index) output += ",";
      output += "{\"id\":" + q(cpus[index].id) + ",\"name\":" + q(cpus[index].name) + ",\"architecture\":" + q(cpus[index].architecture) + "}";
    }
    output += "]}";
    return output;
  }

  auto cpuRegisters(const std::string& cpu) -> std::string {
    auto registers = ares::headless::mddebug::registers(cpu);
    std::string output = "{\"cpu\":" + q(cpu) + ",\"registers\":[";
    for(size_t index = 0; index < registers.size(); ++index) {
      if(index) output += ",";
      output += "{\"name\":" + q(registers[index].name) + ",\"value\":" + std::to_string(registers[index].value) + ",\"display\":" + q(registers[index].display) + "}";
    }
    output += "]}";
    return output;
  }

  auto irqJson(const ares::headless::mddebug::M32XIrqState& irq) -> std::string {
    return "{\"enable\":" + std::string(irq.enable ? "true" : "false")
      + ",\"active\":" + std::string(irq.active ? "true" : "false")
      + "}";
  }

  auto sh2StateJson(const ares::headless::mddebug::M32XCpuState& cpu) -> std::string {
    return "{\"pwm\":" + irqJson(cpu.pwm)
      + ",\"cmd\":" + irqJson(cpu.cmd)
      + ",\"hint\":" + irqJson(cpu.hint)
      + ",\"vint\":" + irqJson(cpu.vint)
      + ",\"vres\":" + irqJson(cpu.vres)
      + "}";
  }

  auto m32xStatus() -> std::string {
    auto status = ares::headless::mddebug::m32xStatus();
    std::string output = "{\"available\":" + std::string(status.available ? "true" : "false");
    if(!status.available) return output + "}";

    output += ",\"adapter_enable\":" + std::string(status.adapterEnable ? "true" : "false")
      + ",\"adapter_reset\":" + std::string(status.adapterReset ? "true" : "false")
      + ",\"reset_enable\":" + std::string(status.resetEnable ? "true" : "false")
      + ",\"cartridge_mode\":" + std::string(status.cartridgeMode ? "true" : "false")
      + ",\"rom_bank\":" + std::to_string(status.romBank)
      + ",\"communication\":[";
    for(size_t index = 0; index < 8; ++index) {
      if(index) output += ",";
      output += "{\"index\":" + std::to_string(index)
        + ",\"value\":" + std::to_string(status.communication[index])
        + ",\"display\":\"0x" + toHex32(status.communication[index]).substr(4)
        + "\"}";
    }
    output += "],\"dreq\":{\"vram\":" + std::string(status.dreq.vram ? "true" : "false")
      + ",\"dma\":" + std::string(status.dreq.dma ? "true" : "false")
      + ",\"active\":" + std::string(status.dreq.active ? "true" : "false")
      + ",\"fifo_empty\":" + std::string(status.dreq.fifoEmpty ? "true" : "false")
      + ",\"fifo_full\":" + std::string(status.dreq.fifoFull ? "true" : "false")
      + ",\"source\":" + std::to_string(status.dreq.source)
      + ",\"target\":" + std::to_string(status.dreq.target)
      + ",\"length\":" + std::to_string(status.dreq.length)
      + "},\"master\":" + sh2StateJson(status.master)
      + ",\"slave\":" + sh2StateJson(status.slave)
      + "}";
    return output;
  }

  auto encodeBreakpointAddress(const std::string& cpu, uint64_t address) -> uint64_t {
    if(cpu == "m68k") return address & 0x00ff'ffffull;
    if(cpu == "mcd-m68k") return 0x0100'0000ull | (address & 0x00ff'ffffull);
    if(cpu == "sh2-master") return 0x1'0000'0000ull | (address & 0xffff'ffffull);
    if(cpu == "sh2-slave") return 0x2'0000'0000ull | (address & 0xffff'ffffull);
    if(cpu == "z80") return 0x3'0000'0000ull | (address & 0xffffull);
    throw std::runtime_error("invalid cpu for breakpoint: " + cpu);
  }

  auto breakpointJson(const BreakpointHandle& breakpoint) -> std::string {
    return "{\"handle\":" + q(breakpoint.handle)
      + ",\"cpu\":" + q(breakpoint.cpu)
      + ",\"address\":" + std::to_string(breakpoint.address)
      + ",\"display\":\"0x" + toHex32(breakpoint.address)
      + "\",\"hit\":" + std::string(nall::GDB::server.isHalted() && nall::GDB::server.currentAddress() == breakpoint.encodedAddress ? "true" : "false")
      + "}";
  }

  auto toHex32(uint64_t value) -> std::string {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out(8, '0');
    for(int shift = 28, index = 0; shift >= 0; shift -= 4, ++index) out[index] = digits[(value >> shift) & 15];
    return out;
  }

  auto breakpointHitJson(const std::string& sessionHandle) -> std::string {
    if(!nall::GDB::server.isHalted()) return "null";
    auto current = nall::GDB::server.currentAddress();
    for(auto& [handle, breakpoint] : breakpoints) {
      if(breakpoint.session == sessionHandle && breakpoint.encodedAddress == current) return breakpointJson(breakpoint);
    }
    return "{\"address\":" + std::to_string(current) + "}";
  }

  auto breakpointCreate(nall::Markup::Node args, Session& session) -> std::string {
    auto cpu = parseString(args, "cpu");
    auto address = parseUInt(args, "address");
    auto encoded = encodeBreakpointAddress(cpu, address);
    auto handle = newHandle("b");
    BreakpointHandle breakpoint{handle, session.handle, cpu, address, encoded};
    breakpoints.emplace(handle, breakpoint);
    nall::GDB::server.addBreakpoint(encoded);
    ares::headless::mddebug::setSh2Recompiler(false);
    return breakpointJson(breakpoint);
  }

  auto breakpointList(Session& session) -> std::string {
    std::string output = "{\"breakpoints\":[";
    bool first = true;
    for(auto& [handle, breakpoint] : breakpoints) {
      if(breakpoint.session != session.handle) continue;
      if(!first) output += ",";
      first = false;
      output += breakpointJson(breakpoint);
    }
    output += "]}";
    return output;
  }

  auto breakpointDelete(nall::Markup::Node args, Session& session) -> std::string {
    auto handle = parseString(args, "breakpoint");
    auto found = breakpoints.find(handle);
    if(found == breakpoints.end() || found->second.session != session.handle) {
      throw std::runtime_error("invalid or stale breakpoint handle: " + handle);
    }
    nall::GDB::server.removeBreakpoint(found->second.encodedAddress);
    nall::GDB::server.resume();
    breakpoints.erase(found);
    if(breakpoints.empty()) ares::headless::mddebug::setSh2Recompiler(true);
    return "{\"ok\":true}";
  }

  auto traceGet(nall::Markup::Node args, Session& session) -> std::string {
    auto limit = parseUInt(args, "limit", 128);
    auto& trace = session.host.trace();
    auto start = trace.size() > limit ? trace.size() - limit : 0;
    std::string output = "{\"lines\":[";
    for(size_t index = start; index < trace.size(); ++index) {
      if(index != start) output += ",";
      output += "{\"component\":" + q(trace[index].component)
        + ",\"cpu\":" + q(trace[index].cpu)
        + ",\"pc\":" + std::to_string(trace[index].pc)
        + ",\"pc_hex\":\"0x" + toHex32(trace[index].pc) + "\""
        + ",\"cycle\":" + std::to_string(trace[index].cycle)
        + ",\"opcode\":" + std::to_string(trace[index].opcode)
        + ",\"width\":" + std::to_string(trace[index].width);
      if(!trace[index].text.empty()) output += ",\"text\":" + q(trace[index].text);
      output += "}";
    }
    output += "]}";
    return output;
  }

  auto cdlStatus(Session& session) -> std::string {
    auto status = session.host.codeDataLogStatus();
    std::string output = "{\"active\":" + std::string(status.active ? "true" : "false")
      + ",\"code_bytes\":" + std::to_string(status.codeBytes)
      + ",\"data_bytes\":" + std::to_string(status.dataBytes)
      + ",\"cpus\":[";
    for(size_t index = 0; index < status.cpus.size(); ++index) {
      if(index) output += ",";
      output += "{\"cpu\":" + q(status.cpus[index].cpu)
        + ",\"code_bytes\":" + std::to_string(status.cpus[index].codeBytes)
        + ",\"data_bytes\":" + std::to_string(status.cpus[index].dataBytes)
        + "}";
    }
    output += "]}";
    return output;
  }

  auto addressJson(const std::string& name, uint64_t value) -> std::string {
    return q(name) + ":" + std::to_string(value) + "," + q(name + "_hex") + ":\"0x" + toHex32(value) + "\"";
  }

  auto disasmJson(Session& session, const ares::headless::CdlAnalysis& analysis, uint64_t maximumRegions, const std::string& exportPath = {}) -> std::string {
    auto returned = maximumRegions == 0 ? analysis.regions.size() : std::min<uint64_t>(maximumRegions, analysis.regions.size());
    std::string output = "{";
    output += "\"schema\":\"ares.disassembly/1\"";
    output += ",\"processor\":{\"byte_bit_count\":8,\"pc_width\":32,\"address_bus_mask\":4294967295}";
    output += ",\"session\":" + q(session.handle);
    output += ",\"system\":" + q(session.host.systemName());
    output += ",\"cpus\":[";
    for(size_t index = 0; index < analysis.cpus.size(); ++index) {
      if(index) output += ",";
      output += "{\"id\":" + q(analysis.cpus[index].cpu) + "}";
    }
    output += "]";
    output += ",\"analysis\":{";
    output += addressJson("start", analysis.start);
    output += "," + addressJson("end", analysis.end);
    output += ",\"recorded_items\":" + std::to_string(analysis.codeBytes + analysis.dataBytes);
    output += ",\"counts\":{";
    output += "\"code\":" + std::to_string(analysis.codeBytes);
    output += ",\"predicted_code\":0";
    output += ",\"offset\":0";
    output += ",\"predicted_offset\":0";
    output += ",\"data\":" + std::to_string(analysis.dataBytes);
    output += ",\"predicted_data\":0";
    output += ",\"unknown\":" + std::to_string(analysis.unknownBytes);
    output += ",\"label\":0";
    output += ",\"predicted_label\":0";
    output += "}}";
    output += ",\"regions\":[";
    for(size_t index = 0; index < returned; ++index) {
      auto& region = analysis.regions[index];
      if(index) output += ",";
      output += "{\"kind\":" + q(region.kind);
      output += ",\"cpu\":" + q(region.cpu);
      output += "," + addressJson("start", region.start);
      output += ",\"size\":" + std::to_string(region.end - region.start);
      output += "," + addressJson("end", region.end);
      output += ",\"confidence\":" + q(region.confidence);
      output += "}";
    }
    output += "]";
    output += ",\"jump_tables\":[]";
    output += ",\"labels\":[]";
    output += ",\"totals\":{\"regions\":" + std::to_string(analysis.regions.size())
      + ",\"regions_returned\":" + std::to_string(returned)
      + ",\"jump_tables\":0,\"labels\":0}";
    output += ",\"truncated\":" + std::string(returned < analysis.regions.size() ? "true" : "false");
    if(returned < analysis.regions.size()) {
      output += ",\"truncated_note\":\"the regions array was capped; raise max_regions or pass path to write the full export\"";
    }
    output += ",\"parse\":{\"source\":\"ares cdl\",\"lines_skipped\":0,\"sections_unknown\":0,\"warnings\":[]}";
    if(!exportPath.empty()) output += ",\"path\":" + q(exportPath);
    output += "}";
    return output;
  }

  auto disasmText(const ares::headless::CdlAnalysis& analysis, uint64_t maximumRegions) -> std::string {
    auto returned = maximumRegions == 0 ? analysis.regions.size() : std::min<uint64_t>(maximumRegions, analysis.regions.size());
    std::ostringstream out;
    out << "schema ares.disassembly/1\n";
    out << "recorded code=" << analysis.codeBytes << " data=" << analysis.dataBytes << " unknown=" << analysis.unknownBytes << "\n";
    out << "regions total=" << analysis.regions.size() << " returned=" << returned << "\n";
    out << "cpu kind confidence start end size\n";
    for(size_t index = 0; index < returned; ++index) {
      auto& region = analysis.regions[index];
      out << region.cpu << ' '
          << region.kind << ' '
          << region.confidence << ' '
          << "0x" << toHex32(region.start) << ' '
          << "0x" << toHex32(region.end) << ' '
          << (region.end - region.start) << "\n";
    }
    return out.str();
  }

  auto writeExportFile(const std::string& path, const std::string& content) -> void {
    auto outputPath = std::filesystem::path(path);
    if(auto parent = outputPath.parent_path(); !parent.empty()) std::filesystem::create_directories(parent);
    std::ofstream file(outputPath, std::ios::binary);
    if(!file) throw std::runtime_error("failed to open export path: " + path);
    file << content;
    if(!file) throw std::runtime_error("failed to write export path: " + path);
  }

  auto disasmExport(nall::Markup::Node args, Session& session) -> std::string {
    auto cpu = parseString(args, "cpu");
    auto format = parseString(args, "format", "json");
    auto maximumRegions = parseUInt(args, "max_regions", 512);
    auto includeUnknown = parseUInt(args, "include_unknown", 0) != 0;
    auto path = parseString(args, "path");
    auto analysis = session.host.codeDataAnalysis(cpu, includeUnknown);

    if(format == "json") {
      if(!path.empty()) writeExportFile(path, disasmJson(session, analysis, 0));
      return disasmJson(session, analysis, maximumRegions, path);
    }

    if(format == "text") {
      auto listing = disasmText(analysis, maximumRegions);
      if(!path.empty()) writeExportFile(path, disasmText(analysis, 0));
      return "{\"format\":\"text\",\"regions\":" + std::to_string(analysis.regions.size())
        + ",\"regions_returned\":" + std::to_string(maximumRegions == 0 ? analysis.regions.size() : std::min<uint64_t>(maximumRegions, analysis.regions.size()))
        + (path.empty() ? "" : ",\"path\":" + q(path))
        + ",\"listing\":" + q(listing) + "}";
    }

    throw std::runtime_error("unsupported disasm.export format: " + format);
  }
};

auto writeResponse(FILE* output, const std::string& id, const std::string& result) -> void {
  std::fprintf(output, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":%s}\n", id.c_str(), result.c_str());
  std::fflush(output);
}

auto writeError(FILE* output, const std::string& id, int code, const std::string& message) -> void {
  std::fprintf(output, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":%d,\"message\":%s}}\n", id.c_str(), code, q(message).c_str());
  std::fflush(output);
}

}

// nall's OBJECT library always links nall/main.cpp, whose
// nall::main(int, char**) refers to nall::main(Arguments). ares-mcpd has its
// own ::main, so this is never called; it only satisfies the linker.
namespace nall { auto main(Arguments) -> void; auto main(Arguments) -> void {} }

auto main() -> int {
  try {
    StdoutRedirect output;
    Daemon daemon;
    std::string line;
    while(std::getline(std::cin, line)) {
      if(line.empty()) continue;
      auto request = nall::JSON::unserialize(line.c_str());
      if(!request) {
        writeError(output.json, "null", -32700, "parse error");
        continue;
      }
      auto id = idJson(request);
      try {
        writeResponse(output.json, id, daemon.dispatch(request));
      } catch(const std::exception& exception) {
        writeError(output.json, id, -32000, exception.what());
      }
    }
    return 0;
  } catch(const std::exception& exception) {
    std::fprintf(stderr, "ares-mcpd: %s\n", exception.what());
    return 1;
  }
}
