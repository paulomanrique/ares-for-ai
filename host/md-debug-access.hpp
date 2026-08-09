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

auto listCpus() -> std::vector<CpuInfo>;
auto registers(const std::string& cpu) -> std::vector<RegisterValue>;
auto setSh2Recompiler(bool enabled) -> void;
auto setSh2InstructionPrologue(bool enabled) -> void;

}
