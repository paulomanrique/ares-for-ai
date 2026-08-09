#pragma once

#include <ares/ares.hpp>

namespace ares::MegaDrive {

enum class DebugCPU : u32 {
  MainM68K,
  MegaCDM68K,
  SH2Master,
  SH2Slave,
};

struct DebugInstructionEvent {
  DebugCPU cpu;
  u64 pc = 0;
  u64 cycle = 0;
  u32 opcode = 0;
  u32 width = 0;
  const char* text = nullptr;
};

struct DebugReadEvent {
  DebugCPU cpu;
  u64 address = 0;
  u64 cycle = 0;
  n1 upper = 0;
  n1 lower = 0;
};

struct DebugHooks {
  void* context = nullptr;
  auto (*instruction)(void*, const DebugInstructionEvent&) -> void = nullptr;
  auto (*read)(void*, const DebugReadEvent&) -> void = nullptr;
  n1 instructionEnabled = 0;
  n1 readEnabled = 0;
  n1 includeText = 0;
};

inline DebugHooks debugHooks;

}
