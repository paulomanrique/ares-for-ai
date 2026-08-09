#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ares::headless::mddebug {

struct CpuInfo {
  std::string id;
  std::string name;
  std::string architecture;
};

struct RegisterValue {
  std::string name;
  uint64_t value = 0;
  std::string display;
};

struct M32XIrqState {
  bool enable = false;
  bool active = false;
};

struct M32XCpuState {
  M32XIrqState pwm;
  M32XIrqState cmd;
  M32XIrqState hint;
  M32XIrqState vint;
  M32XIrqState vres;
};

struct M32XDreqState {
  bool vram = false;
  bool dma = false;
  bool active = false;
  bool fifoEmpty = false;
  bool fifoFull = false;
  uint32_t source = 0;
  uint32_t target = 0;
  uint32_t length = 0;
};

struct M32XStatus {
  bool available = false;
  bool adapterEnable = false;
  bool adapterReset = false;
  bool resetEnable = false;
  bool cartridgeMode = false;
  uint32_t romBank = 0;
  uint16_t communication[8] = {};
  M32XDreqState dreq;
  M32XCpuState master;
  M32XCpuState slave;
};

auto listCpus() -> std::vector<CpuInfo>;
auto registers(const std::string& cpu) -> std::vector<RegisterValue>;
auto m32xStatus() -> M32XStatus;
auto setSh2Recompiler(bool enabled) -> void;
auto setSh2InstructionPrologue(bool enabled) -> void;

}
