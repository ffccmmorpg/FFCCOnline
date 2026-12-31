// A small JSON value: enough for the caravan server's messages and the player's own files.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace FfccOnline {

class Json {
public:
    enum Kind { Null, Bool, Number, String, Array, Object };
    Json() = default;
    Json(bool v) : m_kind(Bool), m_number(v ? 1 : 0) {}
    Json(int v) : m_kind(Number), m_number(v) {}
    Json(int64_t v) : m_kind(Number), m_number(double(v)) {}
    Json(const char* v) : m_kind(String), m_string(v) {}
    Json(std::string v) : m_kind(String), m_string(std::move(v)) {}
    static Json List() { Json j; j.m_kind = Array; return j; }

    // Reading never fails: a missing or differently typed value reads as empty.
    const Json& operator[](const char* key) const;
    const std::vector<Json>& Items() const { return m_items; }
    std::map<std::string, int> Numbers() const { std::map<std::string, int> out; for (const auto& [key, v] : m_fields) if (v.m_kind == Number) out[key] = int(v.Int()); return out; }
    std::string Text() const { return m_kind == String ? m_string : std::string(); }
    int64_t Int(int64_t fallback = 0) const;
    bool True() const { return m_kind == Bool && m_number != 0; }
    bool IsNull() const { return m_kind == Null; }
    bool IsObject() const { return m_kind == Object; }

    Json& Set(const char* key, Json value) { m_kind = Object; m_fields[key] = std::move(value); return *this; }
    void Add(Json value) { m_kind = Array; m_items.push_back(std::move(value)); }

    std::string Dump() const;
    static bool Parse(const std::string& text, Json& out);

private:
    Kind m_kind = Null;
    double m_number = 0;
    std::string m_string;
    std::vector<Json> m_items;
    std::map<std::string, Json> m_fields;
    friend struct JsonParser;
};

std::string ToHex(const uint8_t* data, size_t size);
std::string RandomHex(size_t bytes);
std::string ToBase64(const std::vector<uint8_t>& data);
bool FromBase64(const std::string& text, std::vector<uint8_t>& out);
// PBKDF2-SHA256 of the password, and the answer to the server's one-time challenge.
std::string PasswordKey(const std::string& password, const std::string& saltHex);
std::string PasswordProof(const std::string& keyHex, const std::string& nonceHex);
// What a caravan is known by to those who are not its members (door_of in the server).
std::string DoorOf(const std::string& caravanId);

} // namespace FfccOnline
