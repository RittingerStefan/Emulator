#pragma once

// Minimal pull-style JSON reader for the large machine-generated test suites (SingleStepTests:
// ~1 GB of JSON). Reads values straight out of the text without building a document tree,
// which keeps parsing fast even in debug builds. Supports exactly what those files use:
// objects, arrays, non-negative integers and strings without escape sequences.

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace emu::test {

class JsonCursor {
public:
    explicit JsonCursor(std::string_view text) : text_(text) {}

    // Next non-whitespace character, without consuming it ('\0' at the end).
    char peek()
    {
        skipSpace();
        return pos_ < text_.size() ? text_[pos_] : '\0';
    }

    void expect(char c)
    {
        if (peek() != c)
            fail(std::string("expected '") + c + "'");
        ++pos_;
    }

    // Consumes `c` if it is next.
    bool accept(char c)
    {
        if (peek() != c)
            return false;
        ++pos_;
        return true;
    }

    std::uint64_t number()
    {
        skipSpace();
        const std::size_t start = pos_;
        std::uint64_t value = 0;
        while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9')
            value = value * 10 + static_cast<std::uint64_t>(text_[pos_++] - '0');
        if (pos_ == start)
            fail("expected a number");
        return value;
    }

    std::string_view string()
    {
        expect('"');
        const std::size_t start = pos_;
        while (pos_ < text_.size() && text_[pos_] != '"') {
            if (text_[pos_] == '\\')
                fail("escape sequences are not supported");
            ++pos_;
        }
        if (pos_ >= text_.size())
            fail("unterminated string");
        return text_.substr(start, pos_++ - start);
    }

    // Iterates over an object: calls onKey(key) with the cursor positioned at the value,
    // which the callback must consume (or skip()).
    template <class F>
    void object(F&& onKey)
    {
        expect('{');
        if (accept('}'))
            return;
        do {
            const std::string_view key = string();
            expect(':');
            onKey(key);
        } while (accept(','));
        expect('}');
    }

    // Iterates over an array: calls onElement() with the cursor positioned at each element.
    template <class F>
    void array(F&& onElement)
    {
        expect('[');
        if (accept(']'))
            return;
        do {
            onElement();
        } while (accept(','));
        expect(']');
    }

    // Skips any value.
    void skip()
    {
        switch (peek()) {
        case '{': object([&](std::string_view) { skip(); }); break;
        case '[': array([&] { skip(); }); break;
        case '"': string(); break;
        default:
            while (pos_ < text_.size() && text_[pos_] != ',' && text_[pos_] != '}' && text_[pos_] != ']' &&
                   text_[pos_] != ' ' && text_[pos_] != '\n' && text_[pos_] != '\r' && text_[pos_] != '\t')
                ++pos_;
        }
    }

    bool atEnd() { return peek() == '\0'; }

private:
    void skipSpace()
    {
        while (pos_ < text_.size() &&
               (text_[pos_] == ' ' || text_[pos_] == '\n' || text_[pos_] == '\r' || text_[pos_] == '\t'))
            ++pos_;
    }

    [[noreturn]] void fail(const std::string& what) const
    {
        throw std::runtime_error("JSON parse error at offset " + std::to_string(pos_) + ": " + what);
    }

    std::string_view text_;
    std::size_t pos_ = 0;
};

} // namespace emu::test
