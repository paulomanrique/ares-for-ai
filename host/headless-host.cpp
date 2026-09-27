#include "headless-host.hpp"
#include "md-debug-access.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <nall/encode/png.hpp>
#include <nall/gdb/server.hpp>
#include <stdexcept>

namespace ares::MegaDrive {
  auto load(Node::System& node, string name) -> bool;
  auto option(string name, string value) -> bool;
}

namespace ares::headless {

namespace {

auto toLower(std::string value) -> std::string {
  std::ranges::transform(value, value.begin(), [](unsigned char ch) {
    return (char)std::tolower(ch);
  });
  return value;
}

auto ensureTrailingSlash(std::string path) -> std::string {
  if(path.empty()) return {};
  if(path.back() != '/') path.push_back('/');
  return path;
}

auto resultOk(LoadResult result) -> bool {
  return result == successful;
}

}

HeadlessHost::HeadlessHost() {
  platform = this;
}

HeadlessHost::~HeadlessHost() {
  unload();
  if(platform == this) platform = nullptr;
}

auto HeadlessHost::load(const LoadOptions& options) -> bool {
  unload();

  loadedSystem = options.system;
  frames = 0;
  traceLines.clear();
  clearCodeDataLog();
  statusLines.clear();

  auto base = ensureTrailingSlash(options.baseDirectory.empty() ? ".ares-headless/" : options.baseDirectory);
  std::filesystem::create_directories(base);
  std::filesystem::create_directories(base + "home");
  std::filesystem::create_directories(base + "saves");

  mia::setHomeLocation([base] { return string{base.c_str(), "home/"}; });
  mia::setSaveLocation([base] { return string{base.c_str(), "saves/"}; });
  mia::construct();

  const bool cdSystem = loadedSystem == SystemKind::MegaCD || loadedSystem == SystemKind::MegaCD32X;
  const std::string gameMedium = cdSystem ? "Mega CD" : systemKindName(loadedSystem);
  gamePak = mia::Medium::create(gameMedium.c_str());
  if(!gamePak) throw std::runtime_error("unsupported medium: " + gameMedium);

  auto result = gamePak->load(options.romPath.c_str());
  if(!resultOk(result)) throw std::runtime_error("failed to load ROM: " + loadResultName(result));

  const std::string coreSystem = systemKindName(loadedSystem);
  systemPak = mia::System::create(coreSystem.c_str());
  if(!systemPak) throw std::runtime_error("unsupported system: " + coreSystem);

  if(cdSystem) {
    if(options.biosPath.empty()) {
      throw std::runtime_error(coreSystem + " requires --bios with a Mega CD BIOS image");
    }
    result = systemPak->load(options.biosPath.c_str());
  } else {
    result = systemPak->load();
  }
  if(!resultOk(result)) throw std::runtime_error("failed to load system firmware: " + loadResultName(result));

  discPak = cdSystem ? gamePak : nullptr;

  auto region = chooseRegion();
  MegaDrive::option("TMSS", "false");
  MegaDrive::option("Recompiler", "true");

  string configuration{"[Sega] ", coreSystem.c_str(), " (", region, ")"};
  if(!MegaDrive::load(root, configuration)) {
    throw std::runtime_error("ares MegaDrive::load rejected configuration: " + std::string{configuration});
  }

  if(auto port = root->find<Node::Port>("Cartridge Slot")) {
    port->allocate();
    port->connect();
  }

  if(auto port = root->find<Node::Port>("Mega CD/Disc Tray")) {
    port->allocate();
    port->connect();
  } else if(auto megaCD = root->find<Node::Object>("Mega CD")) {
    if(auto tray = megaCD->find<Node::Port>("Disc Tray")) {
      tray->allocate();
      tray->connect();
    }
  }

  const char* controller = loadedSystem == SystemKind::Mega32X || loadedSystem == SystemKind::MegaCD32X
    ? "Fighting Pad"
    : "Control Pad";
  if(auto port = root->find<Node::Port>("Controller Port 1")) {
    port->allocate(controller);
    port->connect();
  }
  if(auto port = root->find<Node::Port>("Controller Port 2")) {
    port->allocate(controller);
    port->connect();
  }

  root->power();
  return true;
}

auto HeadlessHost::unload() -> void {
  disableInstructionTrace();
  if(root) {
    root->unload();
    root.reset();
  }
  systemPak.reset();
  gamePak.reset();
  discPak.reset();
}

auto HeadlessHost::reset() -> void {
  if(root) root->power(true);
  frames = 0;
  for(auto& [cpu, usage] : cdlUsage) usage.previousM68kPc.reset();
}

auto HeadlessHost::stepFrames(uint32_t frameCount) -> void {
  if(!root) throw std::runtime_error("no ROM loaded");
  for(uint32_t frame : range(frameCount)) {
    if(nall::GDB::server.isHalted()) return;
    root->run();
    if(nall::GDB::server.isHalted()) return;
    ++frames;
  }
}

auto HeadlessHost::ejectDisc() -> void {
  auto tray = discTray();
  if(!tray) throw std::runtime_error("the loaded system has no Mega CD disc tray");
  tray->disconnect();
}

auto HeadlessHost::insertDisc(const std::string& romPath) -> void {
  auto tray = discTray();
  if(!tray) throw std::runtime_error("the loaded system has no Mega CD disc tray");

  auto replacement = mia::Medium::create("Mega CD");
  if(!replacement) throw std::runtime_error("unsupported medium: Mega CD");
  auto result = replacement->load(romPath.c_str());
  if(!resultOk(result)) {
    throw std::runtime_error("failed to load disc: " + loadResultName(result));
  }

  tray->disconnect();
  gamePak = replacement;
  discPak = replacement;
  tray->allocate();
  tray->connect();
}

auto HeadlessHost::discInserted() const -> bool {
  if(auto tray = discTray()) return (bool)tray->connected();
  return false;
}

auto HeadlessHost::saveVideoFrame(const std::string& path) const -> VideoFrameInfo {
  if(latestVideoFrame.empty() || !latestVideoWidth || !latestVideoHeight) {
    throw std::runtime_error("no composed video frame is available yet");
  }
  std::filesystem::path output{path};
  if(output.has_parent_path()) std::filesystem::create_directories(output.parent_path());
  if(!Encode::PNG::RGB8(
      path.c_str(),
      latestVideoFrame.data(),
      latestVideoWidth * sizeof(u32),
      latestVideoWidth,
      latestVideoHeight
  )) {
    throw std::runtime_error("failed to encode video frame: " + path);
  }
  return {latestVideoWidth, latestVideoHeight};
}

auto HeadlessHost::systemName() const -> std::string {
  return systemKindName(loadedSystem);
}

auto HeadlessHost::gameName() const -> std::string {
  if(root) return std::string{root->game()};
  return {};
}

auto HeadlessHost::frameCount() const -> uint64_t {
  return frames;
}

auto HeadlessHost::rootNode() const -> Node::System {
  return root;
}

auto HeadlessHost::memories() const -> std::vector<MemoryInfo> {
  std::vector<MemoryInfo> result;
  for(auto memory : Node::enumerate<Node::Debugger::Memory>(root)) {
    result.push_back({
      std::string{memory->name()},
      std::string{memory->identity()},
      memory->size(),
    });
  }
  return result;
}

auto HeadlessHost::trace() const -> const std::deque<TraceLine>& {
  return traceLines;
}

auto HeadlessHost::clearTrace() -> void {
  traceLines.clear();
}

auto HeadlessHost::enableInstructionTrace(bool includeText) -> uint32_t {
  structuredTraceEnabled = true;
  structuredTraceText = includeText;
  refreshDebugHooks();

  uint32_t count = 0;
  for(auto tracer : Node::enumerate<Node::Debugger::Tracer::Tracer>(root)) {
    if(auto instruction = tracer->cast<Node::Debugger::Tracer::Instruction>()) {
      instruction->setEnabled(false);
      ++count;
    }
  }
  return count;
}

auto HeadlessHost::disableInstructionTrace() -> uint32_t {
  structuredTraceEnabled = false;
  structuredTraceText = false;
  refreshDebugHooks();

  uint32_t count = 0;
  for(auto tracer : Node::enumerate<Node::Debugger::Tracer::Tracer>(root)) {
    if(auto instruction = tracer->cast<Node::Debugger::Tracer::Instruction>()) {
      instruction->setEnabled(false);
      ++count;
    }
  }
  return count;
}

auto HeadlessHost::startCodeDataLog() -> void {
  cdlEnabled = true;
  refreshDebugHooks();
}

auto HeadlessHost::stopCodeDataLog() -> void {
  cdlEnabled = false;
  refreshDebugHooks();
}

auto HeadlessHost::clearCodeDataLog() -> void {
  cdlUsage.clear();
}

auto HeadlessHost::codeDataLogStatus() const -> CdlStatus {
  CdlStatus status;
  status.active = cdlEnabled;
  for(auto& [cpu, usage] : cdlUsage) {
    uint64_t dataBytes = 0;
    for(auto address : usage.data) {
      if(!usage.code.contains(address)) ++dataBytes;
    }
    status.cpus.push_back({cpu, usage.code.size(), dataBytes});
    status.codeBytes += usage.code.size();
    status.dataBytes += dataBytes;
  }
  return status;
}

auto HeadlessHost::codeDataAnalysis(const std::string& cpuFilter, bool includeUnknown) const -> CdlAnalysis {
  CdlAnalysis analysis;
  bool haveRange = false;

  auto appendRegion = [&](std::string cpu, std::string kind, std::string confidence, uint64_t start, uint64_t end) {
    if(end <= start) return;
    analysis.regions.push_back({std::move(cpu), std::move(kind), std::move(confidence), start, end});
    if(!haveRange || start < analysis.start) analysis.start = start;
    if(!haveRange || end > analysis.end) analysis.end = end;
    haveRange = true;
  };

  for(auto& [cpu, usage] : cdlUsage) {
    if(!cpuFilter.empty() && cpu != cpuFilter) continue;

    uint64_t dataBytes = 0;
    std::vector<std::pair<uint64_t, std::string>> observed;
    observed.reserve(usage.code.size() + usage.data.size());

    for(auto address : usage.code) observed.push_back({address, "code"});
    for(auto address : usage.data) {
      if(usage.code.contains(address)) continue;
      observed.push_back({address, "data"});
      ++dataBytes;
    }

    analysis.cpus.push_back({cpu, usage.code.size(), dataBytes});
    analysis.codeBytes += usage.code.size();
    analysis.dataBytes += dataBytes;

    std::sort(observed.begin(), observed.end(), [](auto& lhs, auto& rhs) {
      if(lhs.first != rhs.first) return lhs.first < rhs.first;
      return lhs.second < rhs.second;
    });

    uint64_t previousEnd = 0;
    bool havePrevious = false;
    for(size_t index = 0; index < observed.size();) {
      auto start = observed[index].first;
      auto end = start + 1;
      auto kind = observed[index].second;
      ++index;
      while(index < observed.size() && observed[index].first == end && observed[index].second == kind) {
        ++end;
        ++index;
      }

      if(includeUnknown && havePrevious && previousEnd < start) {
        appendRegion(cpu, "unknown", "predicted", previousEnd, start);
        analysis.unknownBytes += start - previousEnd;
      }
      appendRegion(cpu, kind, "observed", start, end);
      previousEnd = end;
      havePrevious = true;
    }
  }

  std::stable_sort(analysis.regions.begin(), analysis.regions.end(), [](auto& lhs, auto& rhs) {
    if(lhs.start != rhs.start) return lhs.start < rhs.start;
    if(lhs.cpu != rhs.cpu) return lhs.cpu < rhs.cpu;
    return lhs.kind < rhs.kind;
  });

  return analysis;
}

auto HeadlessHost::setInput(const std::string& path, int64_t value) -> void {
  inputValues[path] = value;
}

auto HeadlessHost::inputPaths() const -> std::vector<std::string> {
  std::vector<std::string> paths;
  if(!root) return paths;
  for(auto& input : root->find<Node::Input::Input>()) {
    paths.push_back(inputPath(input));
  }
  std::sort(paths.begin(), paths.end());
  return paths;
}

auto HeadlessHost::pak(Node::Object node) -> std::shared_ptr<vfs::directory> {
  if(!node) return {};
  if(node->name() == "Mega Drive") return systemPak ? systemPak->pak : nullptr;
  if(node->name() == "Mega Drive Cartridge" && !discPak) return gamePak ? gamePak->pak : nullptr;
  if(node->name() == "Mega Drive Cartridge" && discPak) return {};
  if(node->name() == "Mega CD Disc") return discPak ? discPak->pak : nullptr;
  return {};
}

auto HeadlessHost::video(Node::Video::Screen, const u32* data, u32 pitch, u32 width, u32 height) -> void {
  latestVideoWidth = width;
  latestVideoHeight = height;
  latestVideoFrame.resize((size_t)width * height);
  for(u32 row = 0; row < height; ++row) {
    std::memcpy(
      latestVideoFrame.data() + (size_t)row * width,
      reinterpret_cast<const u8*>(data) + (size_t)row * pitch,
      (size_t)width * sizeof(u32)
    );
  }
}

auto HeadlessHost::log(Node::Debugger::Tracer::Tracer tracer, string_view message) -> void {
  if(traceLines.size() >= 4096) traceLines.pop_front();
  traceLines.push_back({
    tracer ? std::string{tracer->component()} : std::string{},
    {},
    0,
    0,
    0,
    0,
    std::string{message},
  });
}

auto HeadlessHost::instructionHook(void* context, const MegaDrive::DebugInstructionEvent& event) -> void {
  if(auto host = static_cast<HeadlessHost*>(context)) host->recordInstruction(event);
}

auto HeadlessHost::readHook(void* context, const MegaDrive::DebugReadEvent& event) -> void {
  if(auto host = static_cast<HeadlessHost*>(context)) host->recordRead(event);
}

auto HeadlessHost::z80LogpointHook(void* context, const MegaDrive::DebugZ80Logpoint& point) -> void {
  auto host = static_cast<HeadlessHost*>(context);
  if(!host || host->z80Log.size() >= 4'000'000) return;
  host->z80Log.push_back({host->frames, point.cycle, point.pc, point.af, point.bc, point.de, point.hl, point.ix, point.iy, point.sp});
}

auto HeadlessHost::setZ80Logpoints(const std::vector<uint16_t>& addresses) -> void {
  z80LogpointMap.assign(65536, 0);
  for(auto address : addresses) z80LogpointMap[address] = 1;
  if(addresses.empty()) {
    z80LogpointMap.clear();
    MegaDrive::debugHooks.z80LogpointMap = nullptr;
    MegaDrive::debugHooks.z80Logpoint = nullptr;
    MegaDrive::debugHooks.z80Context = nullptr;
    return;
  }
  MegaDrive::debugHooks.z80Context = this;
  MegaDrive::debugHooks.z80Logpoint = &HeadlessHost::z80LogpointHook;
  MegaDrive::debugHooks.z80LogpointMap = z80LogpointMap.data();
}

auto HeadlessHost::takeZ80Log(size_t limit) -> std::vector<Z80LogRecord> {
  std::vector<Z80LogRecord> output;
  while(!z80Log.empty() && output.size() < limit) {
    output.push_back(z80Log.front());
    z80Log.pop_front();
  }
  return output;
}

auto HeadlessHost::sh2LogpointHook(void* context, uint32_t cpu, const MegaDrive::DebugSh2Logpoint& point) -> void {
  auto host = static_cast<HeadlessHost*>(context);
  if(!host || host->sh2Log.size() >= 4'000'000) return;
  Sh2LogRecord record{host->frames, point.cycle, point.pc};
  for(uint32_t r = 0; r < 16; r++) record.r[r] = point.r[r];
  host->sh2Log.push_back(record);
}

auto HeadlessHost::setSh2Logpoints(uint32_t cpuMask, const std::vector<uint32_t>& addresses) -> void {
  sh2LogpointList = addresses;
  if(addresses.empty()) {
    MegaDrive::debugHooks.sh2LogpointCount = 0;
    MegaDrive::debugHooks.sh2LogpointList = nullptr;
    MegaDrive::debugHooks.sh2Logpoint = nullptr;
    MegaDrive::debugHooks.sh2Context = nullptr;
    MegaDrive::debugHooks.sh2LogpointCpu = 0;
    refreshDebugHooks();
    return;
  }
  MegaDrive::debugHooks.sh2Context = this;
  MegaDrive::debugHooks.sh2Logpoint = &HeadlessHost::sh2LogpointHook;
  MegaDrive::debugHooks.sh2LogpointList = sh2LogpointList.data();
  MegaDrive::debugHooks.sh2LogpointCount = (uint32_t)sh2LogpointList.size();
  MegaDrive::debugHooks.sh2LogpointCpu = cpuMask;
  refreshDebugHooks();
}

auto HeadlessHost::takeSh2Log(size_t limit) -> std::vector<Sh2LogRecord> {
  std::vector<Sh2LogRecord> output;
  while(!sh2Log.empty() && output.size() < limit) {
    output.push_back(sh2Log.front());
    sh2Log.pop_front();
  }
  return output;
}

auto HeadlessHost::refreshDebugHooks() -> void {
  const bool instructionNeeded = structuredTraceEnabled || cdlEnabled;
  const bool readNeeded = cdlEnabled;
  if(instructionNeeded || readNeeded) {
    MegaDrive::debugHooks.context = this;
    MegaDrive::debugHooks.instruction = instructionNeeded ? &HeadlessHost::instructionHook : nullptr;
    MegaDrive::debugHooks.read = readNeeded ? &HeadlessHost::readHook : nullptr;
    MegaDrive::debugHooks.instructionEnabled = instructionNeeded;
    MegaDrive::debugHooks.readEnabled = readNeeded;
    MegaDrive::debugHooks.includeText = structuredTraceEnabled && structuredTraceText;
  } else if(MegaDrive::debugHooks.context == this) {
    //keep the Z80 logpoint fields, which are set separately
    MegaDrive::debugHooks.context = nullptr;
    MegaDrive::debugHooks.instruction = nullptr;
    MegaDrive::debugHooks.read = nullptr;
    MegaDrive::debugHooks.instructionEnabled = 0;
    MegaDrive::debugHooks.readEnabled = 0;
    MegaDrive::debugHooks.includeText = 0;
  }
  //the SH-2 logpoints run in the same prologue
  mddebug::setSh2InstructionPrologue(instructionNeeded || !sh2LogpointList.empty());
}

auto HeadlessHost::recordInstruction(const MegaDrive::DebugInstructionEvent& event) -> void {
  const char* cpu = "";
  const char* component = "";
  switch(event.cpu) {
  case MegaDrive::DebugCPU::MainM68K: cpu = "m68k"; component = "CPU"; break;
  case MegaDrive::DebugCPU::MegaCDM68K: cpu = "mcd-m68k"; component = "MCD"; break;
  case MegaDrive::DebugCPU::SH2Master: cpu = "sh2-master"; component = "SHM"; break;
  case MegaDrive::DebugCPU::SH2Slave: cpu = "sh2-slave"; component = "SHS"; break;
  case MegaDrive::DebugCPU::APUZ80: cpu = "z80"; component = "APU"; break;
  }

  if(structuredTraceEnabled) {
    if(traceLines.size() >= 4096) traceLines.pop_front();
    traceLines.push_back({
      component,
      cpu,
      event.pc,
      event.cycle,
      event.opcode,
      event.width,
      structuredTraceText && event.text ? std::string{event.text} : std::string{},
    });
  }

  if(cdlEnabled) {
    auto& usage = cdlUsage[cpu];
    auto markRange = [&](uint64_t start, uint64_t end) {
      if(end < start || end - start > 16) return;
      for(uint64_t address = start; address < end; ++address) usage.code.insert(address);
    };

    if(event.cpu == MegaDrive::DebugCPU::SH2Master || event.cpu == MegaDrive::DebugCPU::SH2Slave) {
      markRange(event.pc, event.pc + 2);
    } else {
      markRange(event.pc, event.pc + 2);
      if(usage.previousM68kPc) {
        auto previous = *usage.previousM68kPc;
        if(event.pc > previous + 2 && event.pc <= previous + 16) markRange(previous + 2, event.pc);
      }
      usage.previousM68kPc = event.pc;
    }
  }
}

auto HeadlessHost::recordRead(const MegaDrive::DebugReadEvent& event) -> void {
  if(!cdlEnabled) return;

  const char* cpu = "";
  switch(event.cpu) {
  case MegaDrive::DebugCPU::MainM68K: cpu = "m68k"; break;
  case MegaDrive::DebugCPU::MegaCDM68K: cpu = "mcd-m68k"; break;
  case MegaDrive::DebugCPU::SH2Master: cpu = "sh2-master"; break;
  case MegaDrive::DebugCPU::SH2Slave: cpu = "sh2-slave"; break;
  case MegaDrive::DebugCPU::APUZ80: cpu = "z80"; break;
  }

  auto& usage = cdlUsage[cpu];
  if(event.upper) usage.data.insert(event.address);
  if(event.lower) usage.data.insert(event.address + 1);
}

auto HeadlessHost::input(Node::Input::Input input) -> void {
  if(!input) return;
  auto path = inputPath(input);
  auto value = inputValues.find(path);
  if(auto button = input->cast<Node::Input::Button>()) {
    button->setValue(value != inputValues.end() ? value->second != 0 : false);
  } else if(auto axis = input->cast<Node::Input::Axis>()) {
    axis->setValue(value != inputValues.end() ? value->second : 0);
  }
}

auto HeadlessHost::event(Event event) -> void {
  (void)event;
}

auto HeadlessHost::status(string_view message) -> void {
  statusLines.push_back(std::string{message});
}

auto HeadlessHost::chooseRegion() const -> string {
  string regionList = gamePak && gamePak->pak ? gamePak->pak->attribute("region") : string{};
  auto regions = nall::split_and_strip(regionList, ",");
  auto has = [&](const char* name) {
    return std::ranges::find(regions, string{name}) != regions.end();
  };
  if(has("NTSC-U") || has("NTSC")) return "NTSC-U";
  if(has("NTSC-J")) return "NTSC-J";
  if(has("PAL")) return "PAL";
  return "NTSC-U";
}

auto HeadlessHost::inputPath(Node::Object node) const -> std::string {
  std::vector<std::string> parts;
  for(auto current = node; current; current = Node::parent(current)) {
    parts.push_back(std::string{current->name()});
  }
  std::reverse(parts.begin(), parts.end());

  std::string path;
  for(auto& part : parts) {
    if(part.empty()) continue;
    if(!path.empty()) path += "/";
    path += part;
  }
  return path;
}

auto HeadlessHost::loadResultName(LoadResult result) const -> std::string {
  switch(result.result) {
  case successful: return "successful";
  case noFileSelected: return "noFileSelected";
  case databaseNotFound: return "databaseNotFound";
  case romNotFoundInDatabase: return "romNotFoundInDatabase";
  case romNotFound: return "romNotFound";
  case invalidROM: return "invalidROM";
  case wrongMediaType: return "wrongMediaType";
  case couldNotParseManifest: return "couldNotParseManifest";
  case noFirmware: return "noFirmware";
  case otherError: return "otherError";
  }
  return "unknown";
}

auto HeadlessHost::discTray() const -> Node::Port {
  if(!root) return {};
  if(auto tray = root->find<Node::Port>("Mega CD/Disc Tray")) return tray;
  if(auto megaCD = root->find<Node::Object>("Mega CD")) {
    if(auto tray = megaCD->find<Node::Port>("Disc Tray")) return tray;
  }
  return {};
}

auto parseSystemKind(const std::string& name) -> maybe<SystemKind> {
  auto normalized = toLower(name);
  if(normalized == "md" || normalized == "mega-drive" || normalized == "megadrive") return SystemKind::MegaDrive;
  if(normalized == "32x" || normalized == "mega-32x" || normalized == "mega32x") return SystemKind::Mega32X;
  if(normalized == "mcd" || normalized == "mega-cd" || normalized == "megacd") return SystemKind::MegaCD;
  if(normalized == "32xcd" || normalized == "mcd32x" || normalized == "mega-cd-32x" || normalized == "megacd32x") return SystemKind::MegaCD32X;
  return nothing;
}

auto inferSystemKind(const std::string& romPath) -> SystemKind {
  auto extension = toLower(std::filesystem::path(romPath).extension().string());
  if(extension == ".32x") return SystemKind::Mega32X;
  if(extension == ".cue" || extension == ".chd") return SystemKind::MegaCD;
  return SystemKind::MegaDrive;
}

auto systemKindName(SystemKind kind) -> std::string {
  switch(kind) {
  case SystemKind::MegaDrive: return "Mega Drive";
  case SystemKind::Mega32X: return "Mega 32X";
  case SystemKind::MegaCD: return "Mega CD";
  case SystemKind::MegaCD32X: return "Mega CD 32X";
  }
  return {};
}

}
