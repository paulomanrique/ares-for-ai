#pragma once

#include <ares/ares.hpp>

namespace ares::MegaDrive {

enum class DebugCPU : u32 {
  MainM68K,
  MegaCDM68K,
  SH2Master,
  SH2Slave,
  APUZ80,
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

//ares-for-ai: a Z80 logpoint records the registers when the PC reaches a
//marked address, without stopping (for sound-driver oracles).
struct DebugZ80Logpoint {
  u64 cycle = 0;
  u16 pc = 0, af = 0, bc = 0, de = 0, hl = 0, ix = 0, iy = 0, sp = 0;
};

//ares-for-ai: the same for the SH-2s (r0..r15).
struct DebugSh2Logpoint {
  u64 cycle = 0;
  u32 pc = 0;
  u32 r[16] = {};
};

struct DebugHooks {
  void* context = nullptr;
  auto (*instruction)(void*, const DebugInstructionEvent&) -> void = nullptr;
  auto (*read)(void*, const DebugReadEvent&) -> void = nullptr;
  n1 instructionEnabled = 0;
  n1 readEnabled = 0;
  n1 includeText = 0;
  void* z80Context = nullptr;
  auto (*z80Logpoint)(void*, const DebugZ80Logpoint&) -> void = nullptr;
  const u8* z80LogpointMap = nullptr;  //65536 entries; nonzero = log
  void* sh2Context = nullptr;
  auto (*sh2Logpoint)(void*, u32 cpu, const DebugSh2Logpoint&) -> void = nullptr;
  const u32* sh2LogpointList = nullptr;
  u32 sh2LogpointCount = 0;
  u32 sh2LogpointCpu = 0;  //bit 0 master, bit 1 slave
};

inline DebugHooks debugHooks;

}
