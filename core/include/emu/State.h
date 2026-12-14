#pragma once

// Save-state serialisation.
//
// Components implement a single template so that saving and loading can never drift apart.
// `Self` is const when saving and non-const when loading:
//
//     template <class Self, class Archive>
//     static void serialize(Self& self, Archive& ar) {
//         ar.section("cpu");
//         ar.io(self.a); ar.io(self.x); ar.io(self.ram); // trivially copyable values, arrays, vectors
//     }
//
//     void saveState(StateWriter& w) const override { serialize(*this, w); }
//     void loadState(StateReader& r) override       { serialize(*this, r); }
//
// Serialise fields one by one rather than whole structs, so padding bytes never end up in a
// state (that would make identical states compare unequal).
//
// Data is stored in host byte order; every supported target is little-endian.

#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace emu {

static_assert(std::endian::native == std::endian::little, "save states assume a little-endian host");

class StateError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class StateWriter {
public:
    static constexpr bool isLoading = false;

    template <class T>
        requires std::is_trivially_copyable_v<T>
    void io(const T& value)
    {
        writeBytes({reinterpret_cast<const std::uint8_t*>(&value), sizeof(T)});
    }

    template <class T>
        requires std::is_trivially_copyable_v<T>
    void io(const std::vector<T>& values)
    {
        io(static_cast<std::uint64_t>(values.size()));
        writeBytes({reinterpret_cast<const std::uint8_t*>(values.data()), values.size() * sizeof(T)});
    }

    void io(const std::string& value)
    {
        io(static_cast<std::uint64_t>(value.size()));
        writeBytes({reinterpret_cast<const std::uint8_t*>(value.data()), value.size()});
    }

    // Marks the start of a logical block; the reader verifies the tag, which turns a
    // misaligned load into a clear error instead of silently corrupt state.
    void section(std::string_view tag) { io(std::string(tag)); }

    void writeBytes(std::span<const std::uint8_t> bytes) { data_.insert(data_.end(), bytes.begin(), bytes.end()); }

    const std::vector<std::uint8_t>& data() const { return data_; }
    std::vector<std::uint8_t> take() { return std::move(data_); }

private:
    std::vector<std::uint8_t> data_;
};

class StateReader {
public:
    static constexpr bool isLoading = true;

    explicit StateReader(std::span<const std::uint8_t> data) : data_(data) {}

    template <class T>
        requires std::is_trivially_copyable_v<T>
    void io(T& value)
    {
        readBytes({reinterpret_cast<std::uint8_t*>(&value), sizeof(T)});
    }

    template <class T>
        requires std::is_trivially_copyable_v<T>
    void io(std::vector<T>& values)
    {
        const auto count = readSize(sizeof(T));
        values.resize(count);
        readBytes({reinterpret_cast<std::uint8_t*>(values.data()), count * sizeof(T)});
    }

    void io(std::string& value)
    {
        const auto count = readSize(1);
        value.resize(count);
        readBytes({reinterpret_cast<std::uint8_t*>(value.data()), count});
    }

    template <class T>
        requires std::is_trivially_copyable_v<T>
    T read()
    {
        T value{};
        io(value);
        return value;
    }

    void section(std::string_view tag)
    {
        std::string found;
        io(found);
        if (found != tag)
            throw StateError("save state: expected section '" + std::string(tag) + "', found '" + found + "'");
    }

    void readBytes(std::span<std::uint8_t> out)
    {
        if (out.size() > remaining())
            throw StateError("save state: unexpected end of data");
        std::memcpy(out.data(), data_.data() + pos_, out.size());
        pos_ += out.size();
    }

    std::size_t remaining() const { return data_.size() - pos_; }
    bool atEnd() const { return pos_ == data_.size(); }

private:
    std::size_t readSize(std::size_t elementSize)
    {
        const auto count = read<std::uint64_t>();
        if (elementSize != 0 && count > remaining() / elementSize)
            throw StateError("save state: element count out of range");
        return static_cast<std::size_t>(count);
    }

    std::span<const std::uint8_t> data_;
    std::size_t pos_ = 0;
};

} // namespace emu
