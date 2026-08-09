#include "headless-host.hpp"
#include "md-debug-access.hpp"

#include <algorithm>
#include <filesystem>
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
  MegaDrive::debugHooks.context = this;
  MegaDrive::debugHooks.instruction = &HeadlessHost::instructionHook;
  MegaDrive::debugHooks.instructionEnabled = true;
  MegaDrive::debugHooks.includeText = includeText;
  mddebug::setSh2InstructionPrologue(true);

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
  if(MegaDrive::debugHooks.context == this) {
    MegaDrive::debugHooks.instructionEnabled = false;
    MegaDrive::debugHooks.includeText = false;
    MegaDrive::debugHooks.instruction = nullptr;
    MegaDrive::debugHooks.context = nullptr;
  }
  mddebug::setSh2InstructionPrologue(false);

  uint32_t count = 0;
  for(auto tracer : Node::enumerate<Node::Debugger::Tracer::Tracer>(root)) {
    if(auto instruction = tracer->cast<Node::Debugger::Tracer::Instruction>()) {
      instruction->setEnabled(false);
      ++count;
    }
  }
  return count;
}

auto HeadlessHost::setInput(const std::string& path, int64_t value) -> void {
  inputValues[path] = value;
}

auto HeadlessHost::pak(Node::Object node) -> std::shared_ptr<vfs::directory> {
  if(!node) return {};
  if(node->name() == "Mega Drive") return systemPak ? systemPak->pak : nullptr;
  if(node->name() == "Mega Drive Cartridge" && !discPak) return gamePak ? gamePak->pak : nullptr;
  if(node->name() == "Mega Drive Cartridge" && discPak) return {};
  if(node->name() == "Mega CD Disc") return discPak ? discPak->pak : nullptr;
  return {};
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

auto HeadlessHost::recordInstruction(const MegaDrive::DebugInstructionEvent& event) -> void {
  if(!structuredTraceEnabled) return;
  if(traceLines.size() >= 4096) traceLines.pop_front();

  const char* cpu = "";
  const char* component = "";
  switch(event.cpu) {
  case MegaDrive::DebugCPU::MainM68K: cpu = "m68k"; component = "CPU"; break;
  case MegaDrive::DebugCPU::MegaCDM68K: cpu = "mcd-m68k"; component = "MCD"; break;
  case MegaDrive::DebugCPU::SH2Master: cpu = "sh2-master"; component = "SHM"; break;
  case MegaDrive::DebugCPU::SH2Slave: cpu = "sh2-slave"; component = "SHS"; break;
  }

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
