#include "md-debug-access.hpp"

#include <ares/md/md.hpp>

#include <cstdio>
#include <stdexcept>

namespace ares::headless::mddebug {

namespace {

auto hex32(uint64_t value) -> std::string {
  char buffer[11];
  std::snprintf(buffer, sizeof(buffer), "0x%08llx", (unsigned long long)(value & 0xffff'ffffull));
  return buffer;
}

auto hex16(uint64_t value) -> std::string {
  char buffer[7];
  std::snprintf(buffer, sizeof(buffer), "0x%04llx", (unsigned long long)(value & 0xffffull));
  return buffer;
}

auto reg32(const std::string& name, uint64_t value) -> RegisterValue {
  return {name, value & 0xffff'ffffull, hex32(value)};
}

auto reg16(const std::string& name, uint64_t value) -> RegisterValue {
  return {name, value & 0xffffull, hex16(value)};
}

auto flag(const std::string& name, bool value) -> RegisterValue {
  return {name, value ? 1ull : 0ull, value ? "1" : "0"};
}

auto m68000Registers(ares::M68000& cpu) -> std::vector<RegisterValue> {
  std::vector<RegisterValue> output;
  for(uint32_t index = 0; index < 8; ++index) output.push_back(reg32("d" + std::to_string(index), cpu.r.d[index]));
  for(uint32_t index = 0; index < 8; ++index) output.push_back(reg32("a" + std::to_string(index), cpu.r.a[index]));
  output.push_back(reg32("sp", cpu.r.sp));
  output.push_back(reg32("pc", cpu.r.pc));
  output.push_back(reg16("sr", cpu.readSR()));
  output.push_back(reg16("irc", cpu.r.irc));
  output.push_back(reg16("ir", cpu.r.ir));
  output.push_back(reg16("ird", cpu.r.ird));
  output.push_back(flag("c", cpu.r.c));
  output.push_back(flag("v", cpu.r.v));
  output.push_back(flag("z", cpu.r.z));
  output.push_back(flag("n", cpu.r.n));
  output.push_back(flag("x", cpu.r.x));
  output.push_back({"i", (uint64_t)cpu.r.i, std::to_string((uint32_t)cpu.r.i)});
  output.push_back(flag("s", cpu.r.s));
  output.push_back(flag("t", cpu.r.t));
  output.push_back(flag("stop", cpu.r.stop));
  output.push_back(flag("reset", cpu.r.reset));
  return output;
}

auto sh2Registers(ares::SH2& cpu) -> std::vector<RegisterValue> {
  std::vector<RegisterValue> output;
  for(uint32_t index = 0; index < 16; ++index) output.push_back(reg32("r" + std::to_string(index), cpu.regs.R[index]));
  output.push_back(reg32("pc", cpu.regs.PC));
  output.push_back(reg32("pr", cpu.regs.PR));
  output.push_back(reg32("gbr", cpu.regs.GBR));
  output.push_back(reg32("vbr", cpu.regs.VBR));
  output.push_back(reg32("mach", cpu.regs.MACH));
  output.push_back(reg32("macl", cpu.regs.MACL));
  output.push_back(reg32("ccr", cpu.regs.CCR));
  output.push_back(reg32("sr", (uint32_t)cpu.regs.SR));
  output.push_back(reg32("ppc", cpu.regs.PPC));
  output.push_back(reg32("ppm", cpu.regs.PPM));
  output.push_back(reg32("et", cpu.regs.ET));
  output.push_back(reg32("id", cpu.regs.ID));
  output.push_back(flag("sr_m", cpu.regs.SR.M));
  output.push_back(flag("sr_q", cpu.regs.SR.Q));
  output.push_back({"sr_i", (uint64_t)cpu.regs.SR.I, std::to_string((uint32_t)cpu.regs.SR.I)});
  output.push_back(flag("sr_s", cpu.regs.SR.S));
  output.push_back(flag("sr_t", cpu.regs.SR.T));
  return output;
}

auto z80Registers(ares::Z80& cpu) -> std::vector<RegisterValue> {
  std::vector<RegisterValue> output;
  auto reg8 = [&](const std::string& name, uint64_t value) {
    char buffer[5];
    std::snprintf(buffer, sizeof(buffer), "0x%02llx", (unsigned long long)(value & 0xff));
    output.push_back({name, value & 0xff, buffer});
  };
  reg8("a", cpu.af.byte.hi); reg8("f", cpu.af.byte.lo);
  reg8("b", cpu.bc.byte.hi); reg8("c", cpu.bc.byte.lo);
  reg8("d", cpu.de.byte.hi); reg8("e", cpu.de.byte.lo);
  reg8("h", cpu.hl.byte.hi); reg8("l", cpu.hl.byte.lo);
  output.push_back(reg16("af", cpu.af.word));
  output.push_back(reg16("bc", cpu.bc.word));
  output.push_back(reg16("de", cpu.de.word));
  output.push_back(reg16("hl", cpu.hl.word));
  output.push_back(reg16("af_", cpu.af_.word));
  output.push_back(reg16("bc_", cpu.bc_.word));
  output.push_back(reg16("de_", cpu.de_.word));
  output.push_back(reg16("hl_", cpu.hl_.word));
  output.push_back(reg16("ix", cpu.ix.word));
  output.push_back(reg16("iy", cpu.iy.word));
  output.push_back(reg16("sp", cpu.SP));
  output.push_back(reg16("pc", cpu.PC));
  reg8("i", cpu.ir.byte.hi); reg8("r", cpu.ir.byte.lo);
  output.push_back(flag("iff1", cpu.IFF1));
  output.push_back(flag("iff2", cpu.IFF2));
  output.push_back({"im", (uint64_t)cpu.IM, std::to_string((uint32_t)cpu.IM)});
  output.push_back(flag("halt", cpu.HALT));
  return output;
}

}

auto listCpus() -> std::vector<CpuInfo> {
  std::vector<CpuInfo> output;
  if(MegaDrive::cpu.node) output.push_back({"m68k", "Mega Drive 68000", "m68000"});
  if(MegaDrive::m32x.node) {
    output.push_back({"sh2-master", "32X Master SH-2", "sh2"});
    output.push_back({"sh2-slave", "32X Slave SH-2", "sh2"});
  }
  if(MegaDrive::mcd.node) output.push_back({"mcd-m68k", "Mega CD 68000", "m68000"});
  if(MegaDrive::apu.node) output.push_back({"z80", "Mega Drive Z80", "z80"});
  return output;
}

auto registers(const std::string& cpu) -> std::vector<RegisterValue> {
  if(cpu == "m68k" && MegaDrive::cpu.node) return m68000Registers(MegaDrive::cpu);
  if(cpu == "sh2-master" && MegaDrive::m32x.node) return sh2Registers(MegaDrive::m32x.shm);
  if(cpu == "sh2-slave" && MegaDrive::m32x.node) return sh2Registers(MegaDrive::m32x.shs);
  if(cpu == "mcd-m68k" && MegaDrive::mcd.node) return m68000Registers(MegaDrive::mcd);
  if(cpu == "z80" && MegaDrive::apu.node) return z80Registers(MegaDrive::apu);
  throw std::runtime_error("invalid or unavailable cpu id: " + cpu);
}

auto m32xStatus() -> M32XStatus {
  M32XStatus status;
  if(!MegaDrive::m32x.node) return status;

  status.available = true;
  status.adapterEnable = MegaDrive::m32x.io.adapterEnable;
  status.adapterReset = MegaDrive::m32x.io.adapterReset;
  status.resetEnable = MegaDrive::m32x.io.resetEnable;
  status.cartridgeMode = MegaDrive::m32x.io.cartridgeMode;
  status.romBank = MegaDrive::m32x.io.romBank;
  for(uint32_t index = 0; index < 8; ++index) status.communication[index] = MegaDrive::m32x.communication[index];

  status.dreq.vram = MegaDrive::m32x.dreq.vram;
  status.dreq.dma = MegaDrive::m32x.dreq.dma;
  status.dreq.active = MegaDrive::m32x.dreq.active;
  status.dreq.fifoEmpty = MegaDrive::m32x.dreq.fifo.empty();
  status.dreq.fifoFull = MegaDrive::m32x.dreq.fifo.full();
  status.dreq.source = MegaDrive::m32x.dreq.source;
  status.dreq.target = MegaDrive::m32x.dreq.target;
  status.dreq.length = MegaDrive::m32x.dreq.length;

  auto copyIrq = [](M32XCpuState& output, auto& input) {
    output.pwm = {(bool)input.irq.pwm.enable, (bool)input.irq.pwm.active};
    output.cmd = {(bool)input.irq.cmd.enable, (bool)input.irq.cmd.active};
    output.hint = {(bool)input.irq.hint.enable, (bool)input.irq.hint.active};
    output.vint = {(bool)input.irq.vint.enable, (bool)input.irq.vint.active};
    output.vres = {(bool)input.irq.vres.enable, (bool)input.irq.vres.active};
  };
  copyIrq(status.master, MegaDrive::m32x.shm);
  copyIrq(status.slave, MegaDrive::m32x.shs);
  return status;
}

auto setSh2Recompiler(bool enabled) -> void {
  MegaDrive::option("Recompiler", enabled ? "true" : "false");
}

auto setSh2InstructionPrologue(bool enabled) -> void {
  if(MegaDrive::m32x.node) {
    MegaDrive::m32x.shm.recompiler.reset();
    MegaDrive::m32x.shs.recompiler.reset();
    MegaDrive::m32x.shm.recompiler.callInstructionPrologue = enabled;
    MegaDrive::m32x.shs.recompiler.callInstructionPrologue = enabled;
  }
}

}
