auto CPU::read(n1 upper, n1 lower, n24 address, n16) -> n16 {
  while(bus.acquired()) wait(1);
  //using m68k prefetch for open-bus data
  auto data = bus.read(upper, lower, address, r.irc);
  if(debugHooks.readEnabled && debugHooks.read) {
    DebugReadEvent event{DebugCPU::MainM68K, (u64)address, clock(), upper, lower};
    debugHooks.read(debugHooks.context, event);
  }
  return data;
}

auto CPU::write(n1 upper, n1 lower, n24 address, n16 data) -> void {
  while(bus.acquired()) wait(1);
  return bus.write(upper, lower, address, data);
}
