#include "headless-host.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <unistd.h>

using ares::headless::HeadlessHost;
using ares::headless::LoadOptions;

namespace {

struct Args {
  std::string rom;
  std::string bios;
  std::string system;
  std::string baseDirectory = ".ares-probe/";
  uint32_t frames = 1;
  uint32_t traceLines = 12;
  bool traceText = false;
};

struct ProbeOutput {
  int fd = -1;
  FILE* file = nullptr;

  ProbeOutput() {
    fd = dup(STDOUT_FILENO);
    if(fd < 0) throw std::runtime_error("dup(stdout) failed");
    if(dup2(STDERR_FILENO, STDOUT_FILENO) < 0) throw std::runtime_error("redirect stdout to stderr failed");
    file = fdopen(fd, "w");
    if(!file) throw std::runtime_error("fdopen(saved stdout) failed");
  }

  ~ProbeOutput() {
    if(file) fclose(file);
  }
};

auto usage(FILE* output) -> void {
  std::fprintf(output,
    "usage: ares-probe --rom PATH [--frames N] [--system md|32x|mcd|32xcd] [--bios PATH] [--base-dir PATH] [--trace-text]\n"
    "\n"
    "Mega CD and 32X CD require --bios with a Mega CD BIOS image.\n"
  );
}

auto requireValue(int& index, int argc, char** argv, const char* option) -> const char* {
  if(index + 1 >= argc) {
    throw std::runtime_error(std::string{"missing value for "} + option);
  }
  return argv[++index];
}

auto parseArgs(int argc, char** argv) -> Args {
  Args args;
  for(int index = 1; index < argc; ++index) {
    std::string option = argv[index];
    if(option == "--help" || option == "-h") {
      usage(stdout);
      std::exit(0);
    } else if(option == "--rom") {
      args.rom = requireValue(index, argc, argv, "--rom");
    } else if(option == "--bios") {
      args.bios = requireValue(index, argc, argv, "--bios");
    } else if(option == "--system") {
      args.system = requireValue(index, argc, argv, "--system");
    } else if(option == "--base-dir") {
      args.baseDirectory = requireValue(index, argc, argv, "--base-dir");
    } else if(option == "--frames") {
      args.frames = (uint32_t)std::stoul(requireValue(index, argc, argv, "--frames"));
    } else if(option == "--trace-lines") {
      args.traceLines = (uint32_t)std::stoul(requireValue(index, argc, argv, "--trace-lines"));
    } else if(option == "--trace-text") {
      args.traceText = true;
    } else {
      throw std::runtime_error("unknown argument: " + option);
    }
  }

  if(args.rom.empty()) throw std::runtime_error("--rom is required");
  return args;
}

}

auto main(int argc, char** argv) -> int {
  try {
    auto args = parseArgs(argc, argv);
    ProbeOutput output;

    LoadOptions options;
    options.romPath = args.rom;
    options.biosPath = args.bios;
    options.baseDirectory = args.baseDirectory;
    if(args.system.empty()) {
      options.system = ares::headless::inferSystemKind(args.rom);
    } else if(auto system = ares::headless::parseSystemKind(args.system)) {
      options.system = *system;
    } else {
      throw std::runtime_error("unknown --system value: " + args.system);
    }

    HeadlessHost host;
    host.load(options);
    auto tracerCount = host.enableInstructionTrace(args.traceText);

    auto started = std::chrono::steady_clock::now();
    host.stepFrames(args.frames);
    auto finished = std::chrono::steady_clock::now();
    auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(finished - started).count();

    std::fprintf(output.file, "system: %s\n", host.systemName().c_str());
    std::fprintf(output.file, "game: %s\n", host.gameName().c_str());
    std::fprintf(output.file, "frames: %llu\n", (unsigned long long)host.frameCount());
    std::fprintf(output.file, "elapsed_ms: %lld\n", (long long)elapsedMs);
    std::fprintf(output.file, "instruction_tracers: %u\n", tracerCount);

    auto memories = host.memories();
    std::fprintf(output.file, "memory_nodes: %zu\n", memories.size());
    for(auto& memory : memories) {
      std::fprintf(output.file, "  - %s size=%u identity=%s\n",
        memory.name.c_str(), memory.size, memory.identity.c_str());
    }

    auto& trace = host.trace();
    std::fprintf(output.file, "trace_lines: %zu\n", trace.size());
    auto first = trace.size() > args.traceLines ? trace.size() - args.traceLines : 0;
    for(size_t index = first; index < trace.size(); ++index) {
      std::fprintf(output.file, "  [%s] cpu=%s pc=0x%08llx cycle=%llu opcode=0x%04x width=%u",
        trace[index].component.c_str(),
        trace[index].cpu.c_str(),
        (unsigned long long)trace[index].pc,
        (unsigned long long)trace[index].cycle,
        trace[index].opcode,
        trace[index].width);
      if(!trace[index].text.empty()) std::fprintf(output.file, " text=%s", trace[index].text.c_str());
      std::fprintf(output.file, "\n");
    }

    std::fflush(output.file);
    return trace.empty() ? 2 : 0;
  } catch(const std::exception& exception) {
    std::fprintf(stderr, "ares-probe: %s\\n", exception.what());
    return 1;
  }
}
