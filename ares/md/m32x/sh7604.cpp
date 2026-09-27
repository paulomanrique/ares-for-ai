auto M32X::SH7604::load(Node::Object parent, string name, string bootFile) -> void {
  node = parent->append<Node::Object>(name);
  if(auto fp = system.pak->read(bootFile)) {
    bootROM.allocate(fp->size() >> 1);
    for(auto address : range(bootROM.size())) bootROM.program(address, fp->readm(2L));
  }
  debugger.load(node);
}

auto M32X::SH7604::unload() -> void {
  debugger = {};
  bootROM.reset();
  node.reset();
}

auto M32X::SH7604::main() -> void {
  if(!m32x.io.adapterReset) return step(1000);

  if(!regs.ID) {
    #define raise(type, level, vector, ...) \
      if(SH2::inDelaySlot()) SH2::cyclesUntilRecompilerExit = 0; \
      else { \
        debugger.interrupt(type); \
        __VA_ARGS__; \
        return regs.ET = 1, interrupt(level, vector); \
      }
    if(irq.vres.active && irq.vres.enable) {
      raise("VRES", 14, 71, irq.vres.active = 0);
    } else if(irq.vint.active && irq.vint.enable && regs.SR.I < 12) {
      raise("VINT", 12, 70);
    } else if(irq.hint.active && irq.hint.enable && regs.SR.I < 10) {
      raise("HINT", 10, 69);
    } else if(irq.cmd.active && irq.cmd.enable && regs.SR.I < 8) {
      raise("CMD", 8, 68);
    } else if(irq.pwm.active && irq.pwm.enable && regs.SR.I < 6) {
      raise("PWM", 6, 67);
    }
    #undef raise
  }

  auto pc = regs.PC - 4;
  auto cpuNamespace = this == &m32x.shm ? 0x1'0000'0000ull : 0x2'0000'0000ull;
  if(!nall::GDB::server.reportPC(cpuNamespace | pc)) {
    scheduler.exit(Event::Step);
    return;
  }

  SH2::instruction();
  SH2::intc.run();
  SH2::dmac.run();
  if(m32x.shm.active()) m32x.shm.dmac.dreq[1] = 0;
  if(m32x.shs.active()) m32x.shs.dmac.dreq[1] = 0;
}

auto M32X::SH7604::instructionPrologue(u16 instruction) -> void {
  if(debugHooks.sh2LogpointCount && debugHooks.sh2Logpoint) {
    u32 which = this == &m32x.shm ? 1 : 2;
    if(debugHooks.sh2LogpointCpu & which) {
      u32 pc = regs.PC - 4;
      for(u32 index = 0; index < debugHooks.sh2LogpointCount; index++) {
        if(debugHooks.sh2LogpointList[index] != pc) continue;
        DebugSh2Logpoint point{clock(), pc};
        for(u32 r = 0; r < 16; r++) point.r[r] = regs.R[r];
        debugHooks.sh2Logpoint(debugHooks.sh2Context, which, point);
        break;
      }
    }
  }
  if(debugHooks.instructionEnabled && debugHooks.instruction) {
    auto pc = regs.PC - 4;
    std::string text;
    if(debugHooks.includeText) text = std::string{disassembleInstruction(instruction)};
    DebugInstructionEvent event{
      this == &m32x.shm ? DebugCPU::SH2Master : DebugCPU::SH2Slave,
      pc,
      clock(),
      instruction,
      2,
      text.empty() ? nullptr : text.c_str(),
    };
    debugHooks.instruction(debugHooks.context, event);
  }
  debugger.instruction(instruction);
}

auto M32X::SH7604::internalStep(u32 clocks) -> void {
  if(SH2::Accuracy::Recompiler && m32x.shm.recompiler.enabled) {
    regs.CCR += clocks;
    return;
  }

  step(clocks);
}

auto M32X::SH7604::step(u32 clocks) -> void {
  SH2::frt.run(clocks);
  SH2::wdt.run(clocks);
  Thread::step(clocks);

  cyclesUntilSh2Sync -= clocks;
  cyclesUntilM68kSync -= clocks;

  m32x.vdp.framebufferWait -= min(clocks, m32x.vdp.framebufferWait);

  if(cyclesUntilSh2Sync <= 0) {
    cyclesUntilSh2Sync = minCyclesBetweenSh2Syncs;
    if (m32x.shm.active()) Thread::synchronize(m32x.shs);
    if (m32x.shs.active()) Thread::synchronize(m32x.shm);
  }

  if(cyclesUntilM68kSync <= 0) {
    cyclesUntilM68kSync = minCyclesBetweenM68kSyncs;
    Thread::synchronize(cpu);
  }
}

auto M32X::SH7604::power(bool reset) -> void {
  Thread::create((system.frequency() / 7.0) * 3.0, std::bind_front(&M32X::SH7604::main, this));

  //When tweaking these values, make sure to test the following problematic games:
  // Brutal  - Check for hang in attract mode
  // Chaotix - Check for hang on intro screen or level loading transitions

  SH2::recompilerStepCycles =  200; //Recompiler will force an exit after at least N cycles have passed
  minCyclesBetweenSh2Syncs  =   10; //Do not sync SH2s more than once every N cycles
  minCyclesBetweenM68kSyncs =   50; //Do not sync M68K more than once every N cycles
  SH2::power(reset);
  irq = {};
  irq.vres.enable = 1;
}

auto M32X::SH7604::restart() -> void {
  SH2::power(true);
  irq = {};
  irq.vres.enable = 1;
  Thread::restart(std::bind_front(&M32X::SH7604::main, this));
}

auto M32X::SH7604::syncAll(bool force) -> void {
  SH2::cyclesUntilRecompilerExit = 0;

  if(SH2::Accuracy::Recompiler && m32x.shm.recompiler.enabled && force) {
    cyclesUntilSh2Sync = 0;
    cyclesUntilM68kSync = 0;
    step(regs.CCR);
    regs.CCR = 0;
  }
}

auto M32X::SH7604::syncOtherSh2(bool force) -> void {
  SH2::cyclesUntilRecompilerExit = 0;

  if(SH2::Accuracy::Recompiler && m32x.shm.recompiler.enabled && force) {
    cyclesUntilSh2Sync = 0;
    step(regs.CCR);
    regs.CCR = 0;
  }
}

auto M32X::SH7604::syncM68k(bool force) -> void {
  SH2::cyclesUntilRecompilerExit = 0;

  if(SH2::Accuracy::Recompiler && m32x.shm.recompiler.enabled && force) {
    cyclesUntilM68kSync = 0;
    step(regs.CCR);
    regs.CCR = 0;
  }
}

auto M32X::SH7604::busReadByte(u32 address) -> u32 {
  auto recordRead = [&](n1 upper, n1 lower, u32 aligned) {
    if(debugHooks.readEnabled && debugHooks.read) {
      DebugReadEvent event{this == &m32x.shm ? DebugCPU::SH2Master : DebugCPU::SH2Slave, (u64)aligned, clock(), upper, lower};
      debugHooks.read(debugHooks.context, event);
    }
  };
  if(address & 1) {
    auto aligned = address & ~1;
    u32 data = m32x.readInternal(0, 1, aligned).byte(0);
    recordRead(0, 1, aligned);
    return data;
  } else {
    auto aligned = address & ~1;
    u32 data = m32x.readInternal(1, 0, aligned).byte(1);
    recordRead(1, 0, aligned);
    return data;
  }
}

auto M32X::SH7604::busReadWord(u32 address) -> u32 {
  auto aligned = address & ~1;
  auto data = m32x.readInternal(1, 1, aligned);
  if(debugHooks.readEnabled && debugHooks.read) {
    DebugReadEvent event{this == &m32x.shm ? DebugCPU::SH2Master : DebugCPU::SH2Slave, (u64)aligned, clock(), 1, 1};
    debugHooks.read(debugHooks.context, event);
  }
  return data;
}

auto M32X::SH7604::busReadLong(u32 address) -> u32 {
  auto aligned = address & ~3;
  u32 data = m32x.readInternal(1, 1, aligned | 0) << 16;
  data |= m32x.readInternal(1, 1, aligned | 2) << 0;
  if(debugHooks.readEnabled && debugHooks.read) {
    DebugReadEvent first{this == &m32x.shm ? DebugCPU::SH2Master : DebugCPU::SH2Slave, (u64)(aligned | 0), clock(), 1, 1};
    DebugReadEvent second{this == &m32x.shm ? DebugCPU::SH2Master : DebugCPU::SH2Slave, (u64)(aligned | 2), clock(), 1, 1};
    debugHooks.read(debugHooks.context, first);
    debugHooks.read(debugHooks.context, second);
  }
  return data;
}

auto M32X::SH7604::busWriteByte(u32 address, u32 data) -> void {
  debugger.tracer.instruction->invalidate(address & ~1);
  if(address & 1) {
    m32x.writeInternal(0, 1, address & ~1, data << 8 | (u8)data << 0);
  } else {
    m32x.writeInternal(1, 0, address & ~1, data << 8 | (u8)data << 0);
  }
}

auto M32X::SH7604::busWriteWord(u32 address, u32 data) -> void {
  debugger.tracer.instruction->invalidate(address & ~1);
  m32x.writeInternal(1, 1, address & ~1, data);
}

auto M32X::SH7604::busWriteLong(u32 address, u32 data) -> void {
  debugger.tracer.instruction->invalidate(address & ~3 | 0);
  debugger.tracer.instruction->invalidate(address & ~3 | 2);
  m32x.writeInternal(1, 1, address & ~3 | 0, data >> 16);
  m32x.writeInternal(1, 1, address & ~3 | 2, data >>  0);
}
