// Host-side checkpoint records. RTL state is serialized by Verilator separately.
// Files are local, build-specific debug artifacts, not a portable image format.
#pragma once
#include <cstdint>
#include <istream>
#include <ostream>
#include <stdexcept>
#include <string>
#include <type_traits>

template<class T> void save_value(std::ostream& out, const T& value) {
    static_assert(std::is_trivially_copyable_v<T>);
    out.write(reinterpret_cast<const char*>(&value), sizeof(value));
}
template<class T> void load_value(std::istream& in, T& value) {
    static_assert(std::is_trivially_copyable_v<T>);
    in.read(reinterpret_cast<char*>(&value), sizeof(value));
}
inline void save_value(std::ostream& out, const std::string& value) {
    save_value(out, uint64_t(value.size()));
    out.write(value.data(), value.size());
}
inline void load_value(std::istream& in, std::string& value) {
    uint64_t size;
    load_value(in, size);
    if (size > 1024*1024) throw std::runtime_error("Invalid checkpoint string size");
    value.resize(size);
    in.read(value.data(), size);
}
template<class T> void save_bytes(std::ostream& out, const T& bytes) {
    save_value(out, uint64_t(bytes.size()));
    for (uint8_t byte : bytes) save_value(out, byte);
}
template<class T> void load_bytes(std::istream& in, T& bytes) {
    uint64_t size;
    load_value(in, size);
    if (size > 1024*1024) throw std::runtime_error("Invalid checkpoint byte count");
    bytes.resize(size);
    for (auto& byte : bytes) load_value(in, byte);
}
