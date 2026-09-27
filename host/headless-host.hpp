#pragma once

#include <mia/mia.hpp>
#include <ares/md/debug-hooks.hpp>

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace ares::headless {

enum class SystemKind {
  MegaDrive,
  Mega32X,
  MegaCD,
  MegaCD32X,
};

struct MemoryInfo {
  std::string name;
  std::string identity;
  uint32_t size = 0;
};

struct VideoFrameInfo {
  uint32_t width = 0;
  uint32_t height = 0;
};

struct TraceLine {
  std::string component;
  std::string cpu;
  uint64_t pc = 0;
  uint64_t cycle = 0;
  uint32_t opcode = 0;
  uint32_t width = 0;
  std::string text;
};

struct CdlCpuStatus {
  std::string cpu;
  uint64_t codeBytes = 0;
  uint64_t dataBytes = 0;
};

struct CdlStatus {
  bool active = false;
  uint64_t codeBytes = 0;
  uint64_t dataBytes = 0;
  std::vector<CdlCpuStatus> cpus;
};

struct CdlRegion {
  std::string cpu;
  std::string kind;
  std::string confidence;
  uint64_t start = 0;
  uint64_t end = 0;
};

struct CdlAnalysis {
  uint64_t codeBytes = 0;
  uint64_t dataBytes = 0;
  uint64_t unknownBytes = 0;
  uint64_t start = 0;
  uint64_t end = 0;
  std::vector<CdlCpuStatus> cpus;
  std::vector<CdlRegion> regions;
};

struct Z80LogRecord {
  uint64_t frame = 0;
  uint64_t cycle = 0;
  uint16_t pc = 0, af = 0, bc = 0, de = 0, hl = 0, ix = 0, iy = 0, sp = 0;
};

struct Sh2LogRecord {
  uint64_t frame = 0;
  uint64_t cycle = 0;
  uint32_t pc = 0;
  uint32_t r[16] = {};
};

struct LoadOptions {
  std::string romPath;
  std::string biosPath;
  std::string baseDirectory;
  SystemKind system = SystemKind::MegaDrive;
};

class HeadlessHost : public Platform {
public:
  HeadlessHost();
  ~HeadlessHost();

  auto load(const LoadOptions& options) -> bool;
  auto unload() -> void;
  auto reset() -> void;
  auto stepFrames(uint32_t frames) -> void;
  auto ejectDisc() -> void;
  auto insertDisc(const std::string& romPath) -> void;
  auto discInserted() const -> bool;
  auto saveVideoFrame(const std::string& path) const -> VideoFrameInfo;

  auto systemName() const -> std::string;
  auto gameName() const -> std::string;
  auto frameCount() const -> uint64_t;
  auto rootNode() const -> Node::System;
  auto memories() const -> std::vector<MemoryInfo>;
  auto trace() const -> const std::deque<TraceLine>&;
  auto clearTrace() -> void;
  auto enableInstructionTrace(bool includeText = false) -> uint32_t;
  auto disableInstructionTrace() -> uint32_t;
  auto startCodeDataLog() -> void;
  auto stopCodeDataLog() -> void;
  auto clearCodeDataLog() -> void;
  auto codeDataLogStatus() const -> CdlStatus;
  auto codeDataAnalysis(const std::string& cpuFilter = {}, bool includeUnknown = false) const -> CdlAnalysis;
  auto inputPaths() const -> std::vector<std::string>;
  auto setInput(const std::string& path, int64_t value) -> void;
  auto setZ80Logpoints(const std::vector<uint16_t>& addresses) -> void;
  auto takeZ80Log(size_t limit) -> std::vector<Z80LogRecord>;
  auto z80LogSize() const -> size_t { return z80Log.size(); }
  auto setSh2Logpoints(uint32_t cpuMask, const std::vector<uint32_t>& addresses) -> void;
  auto takeSh2Log(size_t limit) -> std::vector<Sh2LogRecord>;
  auto sh2LogSize() const -> size_t { return sh2Log.size(); }

  auto pak(Node::Object node) -> std::shared_ptr<vfs::directory> override;
  auto video(Node::Video::Screen, const u32* data, u32 pitch, u32 width, u32 height) -> void override;
  auto log(Node::Debugger::Tracer::Tracer tracer, string_view message) -> void override;
  auto input(Node::Input::Input input) -> void override;
  auto event(Event event) -> void override;
  auto status(string_view message) -> void override;

private:
  static auto instructionHook(void* context, const MegaDrive::DebugInstructionEvent& event) -> void;
  static auto readHook(void* context, const MegaDrive::DebugReadEvent& event) -> void;
  static auto z80LogpointHook(void* context, const MegaDrive::DebugZ80Logpoint& point) -> void;
  static auto sh2LogpointHook(void* context, uint32_t cpu, const MegaDrive::DebugSh2Logpoint& point) -> void;
  std::vector<uint8_t> z80LogpointMap;
  std::deque<Z80LogRecord> z80Log;
  std::vector<uint32_t> sh2LogpointList;
  std::deque<Sh2LogRecord> sh2Log;

  auto chooseRegion() const -> string;
  auto inputPath(Node::Object node) const -> std::string;
  auto loadResultName(LoadResult result) const -> std::string;
  auto discTray() const -> Node::Port;
  auto refreshDebugHooks() -> void;
  auto recordInstruction(const MegaDrive::DebugInstructionEvent& event) -> void;
  auto recordRead(const MegaDrive::DebugReadEvent& event) -> void;

  Node::System root;
  std::shared_ptr<mia::Pak> systemPak;
  std::shared_ptr<mia::Pak> gamePak;
  std::shared_ptr<mia::Pak> discPak;
  SystemKind loadedSystem = SystemKind::MegaDrive;
  uint64_t frames = 0;
  std::deque<TraceLine> traceLines;
  bool structuredTraceEnabled = false;
  bool structuredTraceText = false;
  bool cdlEnabled = false;
  struct CpuUsage {
    std::unordered_set<uint64_t> code;
    std::unordered_set<uint64_t> data;
    std::optional<uint64_t> previousM68kPc;
  };
  std::map<std::string, CpuUsage> cdlUsage;
  std::vector<std::string> statusLines;
  std::map<std::string, int64_t> inputValues;
  std::vector<u32> latestVideoFrame;
  u32 latestVideoWidth = 0;
  u32 latestVideoHeight = 0;
};

auto parseSystemKind(const std::string& name) -> maybe<SystemKind>;
auto inferSystemKind(const std::string& romPath) -> SystemKind;
auto systemKindName(SystemKind kind) -> std::string;

}
