#include "Chip8Debugger.h"

#include "Chip8System.h"

#include <cstdio>

namespace emu::systems::chip8 {

std::string disassemble(std::uint16_t op)
{
    const unsigned x = (op >> 8) & 0xF, y = (op >> 4) & 0xF, n = op & 0xF, nn = op & 0xFF, nnn = op & 0xFFF;
    char b[32];
    const auto f = [&](const char* format, auto... args) {
        std::snprintf(b, sizeof b, format, args...);
        return std::string(b);
    };
    switch (op >> 12) {
    case 0x0:
        if (op == 0x00E0)
            return "CLS";
        if (op == 0x00EE)
            return "RET";
        return f("SYS $%03X", nnn);
    case 0x1: return f("JP $%03X", nnn);
    case 0x2: return f("CALL $%03X", nnn);
    case 0x3: return f("SE V%X, #%02X", x, nn);
    case 0x4: return f("SNE V%X, #%02X", x, nn);
    case 0x5:
        if (n == 0)
            return f("SE V%X, V%X", x, y);
        break;
    case 0x6: return f("LD V%X, #%02X", x, nn);
    case 0x7: return f("ADD V%X, #%02X", x, nn);
    case 0x8: {
        static const char* const kOps[16] = {"LD", "OR", "AND", "XOR", "ADD", "SUB", "SHR", "SUBN",
                                             nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, "SHL", nullptr};
        if (kOps[n])
            return f("%s V%X, V%X", kOps[n], x, y);
        break;
    }
    case 0x9:
        if (n == 0)
            return f("SNE V%X, V%X", x, y);
        break;
    case 0xA: return f("LD I, $%03X", nnn);
    case 0xB: return f("JP V0, $%03X", nnn);
    case 0xC: return f("RND V%X, #%02X", x, nn);
    case 0xD: return f("DRW V%X, V%X, %u", x, y, n);
    case 0xE:
        if (nn == 0x9E)
            return f("SKP V%X", x);
        if (nn == 0xA1)
            return f("SKNP V%X", x);
        break;
    case 0xF:
        switch (nn) {
        case 0x07: return f("LD V%X, DT", x);
        case 0x0A: return f("LD V%X, K", x);
        case 0x15: return f("LD DT, V%X", x);
        case 0x18: return f("LD ST, V%X", x);
        case 0x1E: return f("ADD I, V%X", x);
        case 0x29: return f("LD F, V%X", x);
        case 0x33: return f("LD B, V%X", x);
        case 0x55: return f("LD [I], V%X", x);
        case 0x65: return f("LD V%X, [I]", x);
        default: break;
        }
        break;
    default: break;
    }
    return f("DW $%04X", static_cast<unsigned>(op));
}

Chip8Debugger::Chip8Debugger(Chip8System& system) : system_(system)
{
    regions_ = {
        {"Memory", static_cast<std::uint32_t>(Machine::kMemorySize), true},
        {"Display", static_cast<std::uint32_t>(Machine::kWidth * Machine::kHeight), true},
    };
}

DebugControl& Chip8Debugger::control() { return system_.debug_; }

std::vector<RegisterInfo> Chip8Debugger::registers()
{
    const Machine& m = system_.machine_;
    std::vector<RegisterInfo> r;
    for (int i = 0; i < 16; ++i) {
        char name[4];
        std::snprintf(name, sizeof name, "V%X", i);
        r.push_back({"CPU", name, 8, m.v[static_cast<std::size_t>(i)], {}, true});
    }
    r.push_back({"CPU", "I", 16, m.i, {}, true});
    r.push_back({"CPU", "PC", 16, m.pc, {}, true});
    r.push_back({"CPU", "SP", 8, m.sp, {}, true});
    r.push_back({"Timers", "DT", 8, m.delayTimer, {}, true});
    r.push_back({"Timers", "ST", 8, m.soundTimer, {}, true});
    for (int i = 0; i < m.sp && i < 16; ++i)
        r.push_back({"Stack", "[" + std::to_string(i) + "]", 16, m.stack[static_cast<std::size_t>(i)], {}, false});
    return r;
}

void Chip8Debugger::setRegister(std::size_t index, std::uint64_t value)
{
    Machine& m = system_.machine_;
    const auto byte = static_cast<std::uint8_t>(value);
    if (index < 16)
        m.v[index] = byte;
    else if (index == 16)
        m.i = static_cast<std::uint16_t>(value & 0xFFFF);
    else if (index == 17) {
        m.pc = static_cast<std::uint16_t>(value & 0xFFF);
        system_.debug_.resetExecution();
    } else if (index == 18)
        m.sp = static_cast<std::uint8_t>(byte & 0xF);
    else if (index == 19)
        m.delayTimer = byte;
    else if (index == 20)
        m.soundTimer = byte;
}

std::uint32_t Chip8Debugger::programCounter() { return system_.machine_.pc; }

std::uint8_t Chip8Debugger::peek(int region, std::uint32_t address)
{
    const Machine& m = system_.machine_;
    if (region == 0 && address < m.memory.size())
        return m.memory[address];
    if (region == 1 && address < m.display.size())
        return m.display[address];
    return 0;
}

void Chip8Debugger::poke(int region, std::uint32_t address, std::uint8_t value)
{
    Machine& m = system_.machine_;
    if (region == 0 && address < m.memory.size())
        m.memory[address] = value;
    else if (region == 1 && address < m.display.size())
        m.display[address] = value ? 1 : 0;
}

Instruction Chip8Debugger::disassemble(std::uint32_t address)
{
    const auto op = static_cast<std::uint16_t>((peek(0, address & 0xFFF) << 8) | peek(0, (address + 1) & 0xFFF));
    return {chip8::disassemble(op), 2, (op >> 12) == 0x2};
}

void Chip8Debugger::stepInstruction()
{
    // Counts towards the frame's instruction budget, like an instruction run by runFrame().
    if (system_.executed_ < system_.instructionsPerFrame())
        ++system_.executed_;
    system_.machine_.step();
    system_.render();
    system_.debug_.stepped(system_.machine_.pc);
}

} // namespace emu::systems::chip8
