// Verilator 5.044 omits serialization overloads for unpacked POD structs and
// queues. Supply them for this build without modifying CPU RTL or vendor tools.
// POD storage is only portable within the exact executable (checked by run.py).
#pragma once
#include "verilated.h"
#include "verilated_save.h"
#include <type_traits>

template<class T, std::enable_if_t<std::is_class_v<T> &&
                                 std::is_trivially_copyable_v<T>, int> = 0>
VerilatedSerialize& operator<<(VerilatedSerialize& out, const T& value) {
    return out.write(&value, sizeof(value));
}
template<class T, std::enable_if_t<std::is_class_v<T> &&
                                 std::is_trivially_copyable_v<T>, int> = 0>
VerilatedDeserialize& operator>>(VerilatedDeserialize& in, T& value) {
    return in.read(&value, sizeof(value));
}
inline VerilatedSerialize& operator<<(VerilatedSerialize& out, const VlQueue<std::string>& values) {
    out << uint32_t(values.size());
    for (const auto& value : values) out << value;
    return out;
}
inline VerilatedDeserialize& operator>>(VerilatedDeserialize& in, VlQueue<std::string>& values) {
    uint32_t count;
    in >> count;
    if (count > 64) VL_FATAL_MT(__FILE__, __LINE__, "", "Invalid PC trace queue size");
    values.clear();
    for (uint32_t i = 0; i < count; ++i) {
        std::string value;
        in >> value;
        values.push_back(value);
    }
    return in;
}
