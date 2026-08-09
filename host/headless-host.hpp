#pragma once

#include <mia/mia.hpp>
#include <ares/md/debug-hooks.hpp>

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <string>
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

struct TraceLine {
  std::string component;
  std::string cpu;
  uint64_t pc = 0;
  uint64_t cycle = 0;
  uint32_t opcode = 0;
  uint32_t width = 0;
  std::string text;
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

  auto systemName() const -> std::string;
  auto gameName() const -> std::string;
  auto frameCount() const -> uint64_t;
  auto rootNode() const -> Node::System;
  auto memories() const -> std::vector<MemoryInfo>;
  auto trace() const -> const std::deque<TraceLine>&;
  auto clearTrace() -> void;
  auto enableInstructionTrace(bool includeText = false) -> uint32_t;
  auto disableInstructionTrace() -> uint32_t;
  auto setInput(const std::string& path, int64_t value) -> void;

  auto pak(Node::Object node) -> std::shared_ptr<vfs::directory> override;
  auto log(Node::Debugger::Tracer::Tracer tracer, string_view message) -> void override;
  auto input(Node::Input::Input input) -> void override;
  auto event(Event event) -> void override;
  auto status(string_view message) -> void override;

private:
  static auto instructionHook(void* context, const MegaDrive::DebugInstructionEvent& event) -> void;

  auto chooseRegion() const -> string;
  auto inputPath(Node::Object node) const -> std::string;
  auto loadResultName(LoadResult result) const -> std::string;
  auto recordInstruction(const MegaDrive::DebugInstructionEvent& event) -> void;

  Node::System root;
  std::shared_ptr<mia::Pak> systemPak;
  std::shared_ptr<mia::Pak> gamePak;
  std::shared_ptr<mia::Pak> discPak;
  SystemKind loadedSystem = SystemKind::MegaDrive;
  uint64_t frames = 0;
  std::deque<TraceLine> traceLines;
  bool structuredTraceEnabled = false;
  bool structuredTraceText = false;
  std::vector<std::string> statusLines;
  std::map<std::string, int64_t> inputValues;
};

auto parseSystemKind(const std::string& name) -> maybe<SystemKind>;
auto inferSystemKind(const std::string& romPath) -> SystemKind;
auto systemKindName(SystemKind kind) -> std::string;

}
