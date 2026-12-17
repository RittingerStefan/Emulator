#include "DebuggerUi.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>

namespace frontend {

namespace {

constexpr ImU32 kPcRowColour = IM_COL32(70, 90, 30, 255);
constexpr ImU32 kSelectedRowColour = IM_COL32(40, 60, 100, 255);
constexpr ImU32 kBreakpointColour = IM_COL32(220, 50, 50, 255);
constexpr ImVec4 kChangedColour(1.0f, 0.45f, 0.3f, 1.0f);
constexpr double kViewerRefreshSeconds = 0.1;

int hexDigits(std::uint32_t size)
{
    int digits = 1;
    while (digits < 8 && (std::uint64_t{1} << (digits * 4)) < size)
        ++digits;
    return std::max(digits, 2);
}

std::optional<std::uint32_t> parseHex(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '$'))
        text.remove_prefix(1);
    if (text.starts_with("0x") || text.starts_with("0X"))
        text.remove_prefix(2);
    while (!text.empty() && text.back() == ' ')
        text.remove_suffix(1);
    if (text.empty() || text.size() > 8)
        return std::nullopt;
    std::uint32_t value = 0;
    for (char c : text) {
        if (!std::isxdigit(static_cast<unsigned char>(c)))
            return std::nullopt;
        value = value * 16 + static_cast<std::uint32_t>(std::isdigit(static_cast<unsigned char>(c)) ? c - '0'
                                                                                                    : std::toupper(c) - 'A' + 10);
    }
    return value;
}

// Hex digit typed this frame, if any (works without SDL text input being active).
std::optional<int> typedHexDigit()
{
    for (int i = 0; i < 10; ++i)
        if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_0 + i), false) ||
            ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_Keypad0 + i), false))
            return i;
    for (int i = 0; i < 6; ++i)
        if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_A + i), false))
            return 10 + i;
    return std::nullopt;
}

} // namespace

DebuggerUi::~DebuggerUi() { releaseTextures(); }

void DebuggerUi::releaseTextures()
{
    for (auto& v : views_)
        if (v.texture)
            SDL_DestroyTexture(v.texture);
    views_.clear();
}

void DebuggerUi::systemChanged()
{
    releaseTextures();
    tracks_.clear();
    memRegion_ = 0;
    memSelected_.reset();
    selected_.reset();
    followPc_ = true;
    centreOnPc_ = true;
    status_.clear();
}

void DebuggerUi::onStopped(const std::string& status)
{
    status_ = status;
    followPc_ = true;
    centreOnPc_ = true;
    showDebugger = true;
}

std::uint32_t DebuggerUi::wrap(emu::IDebugger& dbg, std::int64_t address) const
{
    const auto& regions = dbg.memoryRegions();
    const std::int64_t size = regions.empty() ? 0x10000 : regions[0].size;
    return static_cast<std::uint32_t>(((address % size) + size) % size);
}

// Variable-length instructions cannot be decoded backwards. Decode forwards from a little
// earlier and keep the start that lands exactly on `address` with the most context.
std::uint32_t DebuggerUi::previousInstruction(emu::IDebugger& dbg, std::uint32_t address)
{
    constexpr int kLookBack = 24;
    for (int back = kLookBack; back >= 1; --back) {
        std::uint32_t at = wrap(dbg, static_cast<std::int64_t>(address) - back);
        std::uint32_t last = at;
        for (int walked = 0; walked < back;) {
            last = at;
            const int len = std::max(1, dbg.disassemble(at).length);
            walked += len;
            at = wrap(dbg, static_cast<std::int64_t>(at) + len);
            if (walked == back)
                return last;
        }
    }
    return wrap(dbg, static_cast<std::int64_t>(address) - 1);
}

bool DebuggerUi::hasExecuteBreakpoint(emu::IDebugger& dbg, std::uint32_t address) const
{
    for (const auto& b : dbg.control().breakpoints())
        if (b.enabled && (b.kinds & emu::BreakExecute) && b.contains(address))
            return true;
    return false;
}

void DebuggerUi::toggleBreakpoint(emu::IDebugger& dbg, std::uint32_t address)
{
    auto list = dbg.control().breakpoints();
    const auto it = std::find_if(list.begin(), list.end(), [&](const emu::Breakpoint& b) {
        return b.start == address && b.end == address && b.kinds == emu::BreakExecute;
    });
    if (it != list.end())
        list.erase(it);
    else
        list.push_back({address, address, emu::BreakExecute, true});
    dbg.control().setBreakpoints(std::move(list));
}

void DebuggerUi::handleShortcuts(emu::IDebugger& dbg, bool paused, std::vector<Command>& commands)
{
    const bool shift = ImGui::GetIO().KeyShift;
    if (ImGui::IsKeyPressed(ImGuiKey_F5, false))
        commands.push_back({paused ? CommandType::Continue : CommandType::Pause});
    if (ImGui::IsKeyPressed(ImGuiKey_F11, true) && !shift)
        commands.push_back({CommandType::StepInto});
    if (ImGui::IsKeyPressed(ImGuiKey_F10, true))
        commands.push_back({CommandType::StepOver});
    if (ImGui::IsKeyPressed(ImGuiKey_F9, false) && selected_)
        toggleBreakpoint(dbg, *selected_);
}

void DebuggerUi::draw(emu::IDebugger* dbg, bool paused, std::uint64_t tick, std::vector<Command>& commands)
{
    if (!dbg) {
        const auto unavailable = [](const char* title, bool& open) {
            if (!open)
                return;
            if (ImGui::Begin(title, &open))
                ImGui::TextDisabled("The running system has no debugger.");
            ImGui::End();
        };
        unavailable("Debugger", showDebugger);
        unavailable("Memory", showMemory);
        unavailable("Viewers", showViewers);
        return;
    }
    if (showDebugger)
        drawDebuggerWindow(*dbg, paused, commands);
    if (showMemory)
        drawMemoryWindow(*dbg);
    if (showViewers)
        drawViewersWindow(*dbg, tick);
}

// =====================================================================================
// Debugger window: toolbar, disassembly | registers + breakpoints
// =====================================================================================

void DebuggerUi::drawDebuggerWindow(emu::IDebugger& dbg, bool paused, std::vector<Command>& commands)
{
    ImGui::SetNextWindowPos(ImVec2(20, 40), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(760, 520), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Debugger", &showDebugger)) {
        ImGui::End();
        return;
    }
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput)
        handleShortcuts(dbg, paused, commands);

    if (paused) {
        if (ImGui::Button("Continue (F5)"))
            commands.push_back({CommandType::Continue});
    } else if (ImGui::Button("Pause (F5)")) {
        commands.push_back({CommandType::Pause});
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!paused);
    if (ImGui::Button("Step into (F11)"))
        commands.push_back({CommandType::StepInto});
    ImGui::SameLine();
    if (ImGui::Button("Step over (F10)"))
        commands.push_back({CommandType::StepOver});
    ImGui::SameLine();
    if (ImGui::Button("Run one frame"))
        commands.push_back({CommandType::RunFrame});
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("%s", paused ? (status_.empty() ? "Paused" : status_.c_str()) : "Running");

    const float rightWidth = 280.0f * ImGui::GetStyle().FontScaleDpi;
    if (ImGui::BeginChild("code", ImVec2(-rightWidth, 0), ImGuiChildFlags_Borders))
        drawDisassembly(dbg, paused, commands);
    ImGui::EndChild();
    ImGui::SameLine();
    if (ImGui::BeginChild("side", ImVec2(0, 0))) {
        if (ImGui::CollapsingHeader("Registers", ImGuiTreeNodeFlags_DefaultOpen))
            drawRegisters(dbg, paused);
        if (ImGui::CollapsingHeader("Breakpoints", ImGuiTreeNodeFlags_DefaultOpen))
            drawBreakpoints(dbg);
    }
    ImGui::EndChild();
    ImGui::End();
}

void DebuggerUi::drawDisassembly(emu::IDebugger& dbg, bool paused, std::vector<Command>& commands)
{
    const std::uint32_t pc = dbg.programCounter();
    const int digits = hexDigits(dbg.memoryRegions().empty() ? 0x10000 : dbg.memoryRegions()[0].size);

    ImGui::SetNextItemWidth(90.0f * ImGui::GetStyle().FontScaleDpi);
    if (ImGui::InputTextWithHint("##goto", "address", gotoText_, sizeof gotoText_,
                                 ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsHexadecimal)) {
        if (auto a = parseHex(gotoText_)) {
            viewAddress_ = wrap(dbg, *a);
            selected_ = viewAddress_;
            followPc_ = false;
        }
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("Follow PC", &followPc_) && followPc_)
        centreOnPc_ = true;
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    ImGui::SetItemTooltip("Click the left margin to toggle a breakpoint (or select a line and press F9).\n"
                          "Right-click a line for more. Mouse wheel scrolls.");

    const float lineHeight = ImGui::GetTextLineHeightWithSpacing();
    const int lines = std::max(4, static_cast<int>(ImGui::GetContentRegionAvail().y / lineHeight) - 1);

    if (followPc_) {
        // Keep the PC on screen; re-centre only when it leaves the visible lines.
        bool visible = false;
        std::uint32_t at = viewAddress_;
        for (int i = 0; i < lines - 2 && !visible; ++i) {
            visible = at == pc;
            at = wrap(dbg, static_cast<std::int64_t>(at) + std::max(1, dbg.disassemble(at).length));
        }
        if (!visible || centreOnPc_) {
            viewAddress_ = pc;
            for (int i = 0; i < lines / 3; ++i)
                viewAddress_ = previousInstruction(dbg, viewAddress_);
        }
        centreOnPc_ = false;
    }

    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) {
        const float wheel = ImGui::GetIO().MouseWheel;
        if (wheel > 0) {
            followPc_ = false;
            for (int i = 0; i < 3; ++i)
                viewAddress_ = previousInstruction(dbg, viewAddress_);
        } else if (wheel < 0) {
            followPc_ = false;
            for (int i = 0; i < 3; ++i)
                viewAddress_ = wrap(dbg, static_cast<std::int64_t>(viewAddress_) + std::max(1, dbg.disassemble(viewAddress_).length));
        }
    }

    if (!ImGui::BeginTable("disassembly", 4, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoPadOuterX))
        return;
    ImGui::TableSetupColumn("bp", ImGuiTableColumnFlags_WidthFixed, lineHeight);
    ImGui::TableSetupColumn("address");
    ImGui::TableSetupColumn("bytes");
    ImGui::TableSetupColumn("instruction", ImGuiTableColumnFlags_WidthStretch);

    std::uint32_t address = viewAddress_;
    for (int line = 0; line < lines; ++line) {
        const emu::Instruction ins = dbg.disassemble(address);
        const int len = std::max(1, ins.length);
        ImGui::PushID(static_cast<int>(address));
        ImGui::TableNextRow();
        if (address == pc)
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, kPcRowColour);
        else if (selected_ && *selected_ == address)
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, kSelectedRowColour);

        // Breakpoint margin.
        ImGui::TableSetColumnIndex(0);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("bp", ImVec2(lineHeight, ImGui::GetTextLineHeight())))
            toggleBreakpoint(dbg, address);
        const ImVec2 centre(p.x + lineHeight * 0.5f, p.y + ImGui::GetTextLineHeight() * 0.5f);
        if (hasExecuteBreakpoint(dbg, address))
            ImGui::GetWindowDrawList()->AddCircleFilled(centre, ImGui::GetTextLineHeight() * 0.35f, kBreakpointColour);
        else if (ImGui::IsItemHovered())
            ImGui::GetWindowDrawList()->AddCircle(centre, ImGui::GetTextLineHeight() * 0.35f, kBreakpointColour);

        ImGui::TableSetColumnIndex(1);
        char text[32];
        std::snprintf(text, sizeof text, "%s%0*X", address == pc ? ">" : " ", digits, address);
        if (ImGui::Selectable(text, selected_ && *selected_ == address,
                              ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
            selected_ = address;
        if (ImGui::BeginPopupContextItem("line")) {
            selected_ = address;
            if (ImGui::MenuItem("Toggle breakpoint", "F9"))
                toggleBreakpoint(dbg, address);
            if (ImGui::MenuItem("Run to here", nullptr, false, paused))
                commands.push_back({CommandType::RunTo, address});
            if (ImGui::MenuItem("Set PC here", nullptr, false, paused)) {
                const auto regs = dbg.registers();
                for (std::size_t i = 0; i < regs.size(); ++i)
                    if (regs[i].name == "PC" && regs[i].editable)
                        dbg.setRegister(i, address);
            }
            ImGui::EndPopup();
        }

        ImGui::TableSetColumnIndex(2);
        std::string bytes;
        for (int i = 0; i < len && i < 4; ++i) {
            char b[4];
            std::snprintf(b, sizeof b, "%02X ", dbg.peek(0, wrap(dbg, static_cast<std::int64_t>(address) + i)));
            bytes += b;
        }
        ImGui::TextDisabled("%-9s", bytes.c_str());

        ImGui::TableSetColumnIndex(3);
        ImGui::TextUnformatted(ins.text.c_str());
        ImGui::PopID();
        address = wrap(dbg, static_cast<std::int64_t>(address) + len);
    }
    ImGui::EndTable();
}

void DebuggerUi::drawRegisters(emu::IDebugger& dbg, bool paused)
{
    const auto regs = dbg.registers();
    std::string group;
    bool open = false;
    for (std::size_t i = 0; i < regs.size(); ++i) {
        const auto& r = regs[i];
        if (r.group != group) {
            if (open)
                ImGui::EndTable();
            group = r.group;
            ImGui::SeparatorText(group.c_str());
            open = ImGui::BeginTable(group.c_str(), 2, ImGuiTableFlags_SizingFixedFit);
        }
        if (!open)
            continue;
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted(r.name.c_str());
        ImGui::TableSetColumnIndex(1);
        const int digits = std::max(1, (r.bits + 3) / 4);
        const std::uint64_t mask = r.bits >= 64 ? ~0ull : ((1ull << r.bits) - 1);
        if (!r.hex) {
            ImGui::Text("%llu", static_cast<unsigned long long>(r.value));
        } else if (r.editable && paused) {
            std::uint64_t value = r.value;
            char format[16];
            std::snprintf(format, sizeof format, "%%0%dllX", digits);
            ImGui::SetNextItemWidth(ImGui::CalcTextSize("0").x * static_cast<float>(digits + 2) +
                                    ImGui::GetStyle().FramePadding.x * 2);
            if (ImGui::InputScalar("##v", ImGuiDataType_U64, &value, nullptr, nullptr, format,
                                   ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_EnterReturnsTrue))
                dbg.setRegister(i, value & mask);
        } else {
            ImGui::Text("%0*llX", digits, static_cast<unsigned long long>(r.value));
        }
        // Flags: one letter per bit, upper case when set; click to toggle.
        if (!r.flags.empty()) {
            const int n = static_cast<int>(r.flags.size());
            for (int b = 0; b < n; ++b) {
                const char letter = r.flags[static_cast<std::size_t>(b)];
                const int bit = n - 1 - b;
                const bool set = (r.value >> bit) & 1u;
                ImGui::SameLine(0, b == 0 ? -1.0f : 2.0f);
                char label[8];
                std::snprintf(label, sizeof label, "%c##f%d", set ? static_cast<char>(std::toupper(letter))
                                                                 : static_cast<char>(std::tolower(letter)),
                              b);
                if (letter == '-') {
                    ImGui::TextDisabled("-");
                    continue;
                }
                if (!set)
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                const bool clicked = ImGui::SmallButton(label);
                if (!set)
                    ImGui::PopStyleColor();
                if (clicked && r.editable && paused)
                    dbg.setRegister(i, r.value ^ (1ull << bit));
            }
        }
        ImGui::PopID();
    }
    if (open)
        ImGui::EndTable();
}

void DebuggerUi::drawBreakpoints(emu::IDebugger& dbg)
{
    auto list = dbg.control().breakpoints();
    bool changed = false;
    const int digits = hexDigits(dbg.memoryRegions().empty() ? 0x10000 : dbg.memoryRegions()[0].size);

    if (ImGui::BeginTable("breakpoints", 5, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
        for (std::size_t i = 0; i < list.size(); ++i) {
            auto& b = list[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            changed |= ImGui::Checkbox("##on", &b.enabled);
            ImGui::TableSetColumnIndex(1);
            if (b.start == b.end)
                ImGui::Text("%0*X", digits, b.start);
            else
                ImGui::Text("%0*X-%0*X", digits, b.start, digits, b.end);
            ImGui::TableSetColumnIndex(2);
            ImGui::Text("%s%s%s", (b.kinds & emu::BreakExecute) ? "X" : "", (b.kinds & emu::BreakRead) ? "R" : "",
                        (b.kinds & emu::BreakWrite) ? "W" : "");
            ImGui::TableSetColumnIndex(3);
            if (ImGui::SmallButton("Go") && (b.kinds & emu::BreakExecute)) {
                viewAddress_ = b.start;
                followPc_ = false;
            }
            ImGui::TableSetColumnIndex(4);
            if (ImGui::SmallButton("x")) {
                list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
                changed = true;
                ImGui::PopID();
                break;
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (list.empty())
        ImGui::TextDisabled("No breakpoints.");

    ImGui::SetNextItemWidth(-1);
    const bool enter = ImGui::InputTextWithHint("##new", "address or range, e.g. C000 or 0300-03FF", breakText_,
                                                sizeof breakText_, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::Checkbox("Execute", &breakExec_);
    ImGui::SameLine();
    ImGui::Checkbox("Read", &breakRead_);
    ImGui::SameLine();
    ImGui::Checkbox("Write", &breakWrite_);
    ImGui::SameLine();
    if (ImGui::Button("Add") || enter) {
        const std::string text = breakText_;
        const auto dash = text.find('-');
        const auto start = parseHex(text.substr(0, dash));
        const auto end = dash == std::string::npos ? start : parseHex(text.substr(dash + 1));
        const std::uint8_t kinds = static_cast<std::uint8_t>((breakExec_ ? emu::BreakExecute : 0) |
                                                             (breakRead_ ? emu::BreakRead : 0) |
                                                             (breakWrite_ ? emu::BreakWrite : 0));
        if (!start || !end || *end < *start) {
            breakError_ = "Enter a hex address or a range like 0300-03FF.";
        } else if (!kinds) {
            breakError_ = "Pick at least one of execute / read / write.";
        } else {
            list.push_back({*start, *end, kinds, true});
            changed = true;
            breakText_[0] = 0;
            breakError_.clear();
        }
    }
    if (!breakError_.empty())
        ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s", breakError_.c_str());
    ImGui::TextDisabled("Read/write watchpoints stop after the instruction that\naccessed the address.");

    if (changed)
        dbg.control().setBreakpoints(std::move(list));
}

// =====================================================================================
// Memory window
// =====================================================================================

void DebuggerUi::drawMemoryWindow(emu::IDebugger& dbg)
{
    ImGui::SetNextWindowPos(ImVec2(60, 400), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(620, 420), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Memory", &showMemory)) {
        ImGui::End();
        return;
    }
    const auto& regions = dbg.memoryRegions();
    if (regions.empty()) {
        ImGui::TextDisabled("No memory to show.");
        ImGui::End();
        return;
    }
    memRegion_ = std::clamp(memRegion_, 0, static_cast<int>(regions.size()) - 1);
    tracks_.resize(regions.size());

    ImGui::SetNextItemWidth(170.0f * ImGui::GetStyle().FontScaleDpi);
    if (ImGui::BeginCombo("##region", regions[static_cast<std::size_t>(memRegion_)].name.c_str())) {
        for (int r = 0; r < static_cast<int>(regions.size()); ++r)
            if (ImGui::Selectable(regions[static_cast<std::size_t>(r)].name.c_str(), r == memRegion_)) {
                memRegion_ = r;
                memSelected_.reset();
            }
        ImGui::EndCombo();
    }
    const auto& region = regions[static_cast<std::size_t>(memRegion_)];
    const int digits = hexDigits(region.size);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f * ImGui::GetStyle().FontScaleDpi);
    if (ImGui::InputTextWithHint("##goto", "go to", memGoto_, sizeof memGoto_,
                                 ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsHexadecimal)) {
        if (auto a = parseHex(memGoto_); a && *a < region.size) {
            memSelected_ = *a;
            memScrollTo_ = *a;
        }
    }
    ImGui::SameLine();
    if (memSelected_)
        ImGui::Text("%0*X = %02X (%u)%s", digits, *memSelected_, dbg.peek(memRegion_, *memSelected_),
                    dbg.peek(memRegion_, *memSelected_), region.writable ? "  type hex digits to edit" : "  read-only");
    else
        ImGui::TextDisabled("%s", region.writable ? "Click a byte to edit it." : "Read-only.");

    // Change tracking: bytes that changed recently are highlighted.
    MemoryTrack& track = tracks_[static_cast<std::size_t>(memRegion_)];
    if (track.last.size() != region.size) {
        track.last.resize(region.size);
        track.changedAt.assign(region.size, -100.0f);
        for (std::uint32_t a = 0; a < region.size; ++a)
            track.last[a] = dbg.peek(memRegion_, a);
    }
    const float now = static_cast<float>(ImGui::GetTime());

    if (ImGui::BeginChild("bytes", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoNav)) {
        const bool focused = ImGui::IsWindowFocused();
        const float charW = ImGui::CalcTextSize("0").x;
        const float lineH = ImGui::GetTextLineHeightWithSpacing();
        const int rows = static_cast<int>((region.size + 15) / 16);

        if (memScrollTo_) {
            ImGui::SetScrollY(static_cast<float>(*memScrollTo_ / 16) * lineH - ImGui::GetWindowHeight() / 3);
            memScrollTo_.reset();
        }

        // Keyboard editing and navigation of the selected byte.
        if (focused && memSelected_) {
            std::int64_t sel = *memSelected_;
            if (region.writable)
                if (auto digit = typedHexDigit()) {
                    const std::uint8_t old = dbg.peek(memRegion_, *memSelected_);
                    const auto value = static_cast<std::uint8_t>(memSecondNibble_ ? (old & 0xF0) | *digit
                                                                                  : (*digit << 4) | (old & 0x0F));
                    dbg.poke(memRegion_, *memSelected_, value);
                    if (memSecondNibble_)
                        ++sel;
                    memSecondNibble_ = !memSecondNibble_;
                }
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow))
                --sel;
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow))
                ++sel;
            if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))
                sel -= 16;
            if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))
                sel += 16;
            sel = std::clamp<std::int64_t>(sel, 0, static_cast<std::int64_t>(region.size) - 1);
            if (static_cast<std::uint32_t>(sel) != *memSelected_) {
                memSelected_ = static_cast<std::uint32_t>(sel);
                memSecondNibble_ = false;
                const float y = static_cast<float>(sel / 16) * lineH;
                if (y < ImGui::GetScrollY())
                    ImGui::SetScrollY(y);
                else if (y + lineH > ImGui::GetScrollY() + ImGui::GetWindowHeight())
                    ImGui::SetScrollY(y + lineH - ImGui::GetWindowHeight());
            }
        }

        ImGuiListClipper clipper;
        clipper.Begin(rows, lineH);
        while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                const std::uint32_t base = static_cast<std::uint32_t>(row) * 16;
                ImGui::TextDisabled("%0*X", digits, base);
                char ascii[17] = {};
                for (std::uint32_t col = 0; col < 16; ++col) {
                    const std::uint32_t a = base + col;
                    ImGui::SameLine(0, col == 8 ? charW * 1.5f : charW * 0.6f);
                    if (a >= region.size) {
                        ImGui::TextUnformatted("  ");
                        ascii[col] = ' ';
                        continue;
                    }
                    const std::uint8_t v = dbg.peek(memRegion_, a);
                    if (track.last[a] != v) {
                        track.last[a] = v;
                        track.changedAt[a] = now;
                    }
                    ascii[col] = v >= 0x20 && v < 0x7F ? static_cast<char>(v) : '.';
                    char label[16];
                    std::snprintf(label, sizeof label, "%02X##%X", v, a);
                    const float age = now - track.changedAt[a];
                    const bool recent = age < 1.0f;
                    if (recent) {
                        ImVec4 c = kChangedColour;
                        const ImVec4 normal = ImGui::GetStyleColorVec4(ImGuiCol_Text);
                        c.x += (normal.x - c.x) * age;
                        c.y += (normal.y - c.y) * age;
                        c.z += (normal.z - c.z) * age;
                        ImGui::PushStyleColor(ImGuiCol_Text, c);
                    }
                    if (ImGui::Selectable(label, memSelected_ && *memSelected_ == a, 0, ImVec2(charW * 2, 0))) {
                        memSelected_ = a;
                        memSecondNibble_ = false;
                    }
                    if (recent)
                        ImGui::PopStyleColor();
                }
                ImGui::SameLine(0, charW * 2);
                ImGui::TextDisabled("%s", ascii);
            }
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

// =====================================================================================
// Viewers
// =====================================================================================

void DebuggerUi::drawViewersWindow(emu::IDebugger& dbg, std::uint64_t tick)
{
    ImGui::SetNextWindowPos(ImVec2(520, 120), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(560, 560), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Viewers", &showViewers)) {
        ImGui::End();
        return;
    }
    const auto& views = dbg.views();
    if (views.empty()) {
        ImGui::TextDisabled("This system has no viewers.");
        ImGui::End();
        return;
    }
    if (views_.size() != views.size()) {
        releaseTextures();
        views_.resize(views.size());
        for (std::size_t i = 0; i < views.size(); ++i)
            for (const auto& s : views[i].settings)
                views_[i].settings.push_back(s.defaultChoice);
    }

    if (ImGui::BeginTabBar("views")) {
        for (std::size_t i = 0; i < views.size(); ++i) {
            const auto& view = views[i];
            ViewState& state = views_[i];
            if (!ImGui::BeginTabItem(view.name.c_str()))
                continue;

            for (std::size_t s = 0; s < view.settings.size(); ++s) {
                const auto& setting = view.settings[s];
                int& choice = state.settings[s];
                ImGui::SetNextItemWidth(150.0f * ImGui::GetStyle().FontScaleDpi);
                if (ImGui::BeginCombo(setting.name.c_str(), setting.choices[static_cast<std::size_t>(choice)].c_str())) {
                    for (int c = 0; c < static_cast<int>(setting.choices.size()); ++c)
                        if (ImGui::Selectable(setting.choices[static_cast<std::size_t>(c)].c_str(), c == choice)) {
                            choice = c;
                            state.dirty = true;
                        }
                    ImGui::EndCombo();
                }
                ImGui::SameLine();
            }
            ImGui::SetNextItemWidth(100.0f * ImGui::GetStyle().FontScaleDpi);
            ImGui::SliderInt("Zoom", &state.zoom, 1, 4, "%dx");

            // Redraw when emulation moved on (at most 10 times a second) or settings changed.
            const double now = ImGui::GetTime();
            if (state.dirty || (state.tick != tick && now - state.renderedAt >= kViewerRefreshSeconds)) {
                dbg.renderView(static_cast<int>(i), state.settings, state.image);
                state.tick = tick;
                state.renderedAt = now;
                state.dirty = false;
                if (state.texture && (state.texture->w != state.image.width() || state.texture->h != state.image.height())) {
                    SDL_DestroyTexture(state.texture);
                    state.texture = nullptr;
                }
                if (!state.texture && state.image.width() > 0) {
                    state.texture = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                                      state.image.width(), state.image.height());
                    if (state.texture)
                        SDL_SetTextureScaleMode(state.texture, SDL_SCALEMODE_NEAREST);
                }
                if (state.texture)
                    SDL_UpdateTexture(state.texture, nullptr, state.image.pixels().data(),
                                      state.image.width() * static_cast<int>(sizeof(emu::Pixel)));
            }

            if (state.texture && ImGui::BeginChild("image", ImVec2(0, 0), ImGuiChildFlags_None,
                                                   ImGuiWindowFlags_HorizontalScrollbar)) {
                const float zoom = static_cast<float>(state.zoom);
                const ImVec2 origin = ImGui::GetCursorScreenPos();
                ImGui::Image(ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(state.texture))),
                             ImVec2(static_cast<float>(state.image.width()) * zoom,
                                    static_cast<float>(state.image.height()) * zoom));
                if (ImGui::IsItemHovered()) {
                    const ImVec2 mouse = ImGui::GetIO().MousePos;
                    const int x = static_cast<int>((mouse.x - origin.x) / zoom);
                    const int y = static_cast<int>((mouse.y - origin.y) / zoom);
                    const std::string text = dbg.describeView(static_cast<int>(i), state.settings, x, y);
                    if (!text.empty())
                        ImGui::SetTooltip("%s", text.c_str());
                }
            }
            if (state.texture)
                ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

} // namespace frontend
