#include "online_json.h"

#include <cryptopp/hmac.h>
#include <cryptopp/pwdbased.h>
#include <cryptopp/sha.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>

namespace FfccOnline {

const Json& Json::operator[](const char* key) const {
    static const Json none;
    const auto it = m_fields.find(key);
    return it == m_fields.end() ? none : it->second;
}

int64_t Json::Int(int64_t fallback) const {
    return m_kind == Number && std::fabs(m_number) < 9e15 ? int64_t(m_number) : fallback;
}

std::string Json::Dump() const {
    std::string out;
    const auto quote = [&out](const std::string& s) {
        out += '"';
        for (const char c : s) {
            if (c == '"' || c == '\\') { out += '\\'; out += c; }
            else if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) >= 0x7F) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(c));
                out += buf;
            } else out += c;
        }
        out += '"';
    };
    switch (m_kind) {
    case Null: out = "null"; break;
    case Bool: out = m_number != 0 ? "true" : "false"; break;
    case Number: out = std::to_string(int64_t(m_number)); break;
    case String: quote(m_string); break;
    case Array:
        out = "[";
        for (const Json& j : m_items) { if (out.size() > 1) out += ','; out += j.Dump(); }
        out += ']';
        break;
    case Object:
        out = "{";
        for (const auto& [k, v] : m_fields) { if (out.size() > 1) out += ','; quote(k); out += ':'; out += v.Dump(); }
        out += '}';
        break;
    }
    return out;
}

struct JsonParser {
    const char* p;
    const char* end;

    void Space() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p; }
    bool Take(char c) { Space(); if (p < end && *p == c) { ++p; return true; } return false; }
    bool Word(const char* w) {
        const char* q = p;
        while (*w) if (q >= end || *q++ != *w++) return false;
        p = q;
        return true;
    }
    bool Str(std::string& out) {
        if (!Take('"')) return false;
        while (p < end && *p != '"') {
            if (*p != '\\') { out += *p++; continue; }
            if (++p >= end) return false;
            const char c = *p++;
            if (c == 'u') {
                if (end - p < 4) return false;
                const unsigned v = unsigned(std::strtoul(std::string(p, 4).c_str(), nullptr, 16));
                p += 4;
                out += v < 0x100 ? char(v) : '?';   // the game's font has no more than this
            } else out += c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c;
        }
        if (p >= end) return false;
        ++p;
        return true;
    }
    bool Value(Json& j, int depth) {
        if (depth > 16) return false;
        Space();
        if (p >= end) return false;
        if (*p == '"') { j.m_kind = Json::String; return Str(j.m_string); }
        if (*p == '{') {
            ++p; j.m_kind = Json::Object;
            if (Take('}')) return true;
            do {
                std::string key; Space();
                if (!Str(key) || !Take(':') || !Value(j.m_fields[key] = Json(), depth + 1)) return false;
            } while (Take(','));
            return Take('}');
        }
        if (*p == '[') {
            ++p; j.m_kind = Json::Array;
            if (Take(']')) return true;
            do { j.m_items.emplace_back(); if (!Value(j.m_items.back(), depth + 1)) return false; } while (Take(','));
            return Take(']');
        }
        if (Word("true")) { j = Json(true); return true; }
        if (Word("false")) { j = Json(false); return true; }
        if (Word("null")) { j = Json(); return true; }
        const char* start = p;
        while (p < end && ((*p >= '0' && *p <= '9') || *p == '-' || *p == '+' || *p == '.' || *p == 'e' || *p == 'E')) ++p;
        if (p == start) return false;
        j.m_kind = Json::Number;
        j.m_number = std::strtod(std::string(start, p).c_str(), nullptr);
        return std::isfinite(j.m_number);
    }
};

bool Json::Parse(const std::string& text, Json& out) {
    JsonParser parser{text.data(), text.data() + text.size()};
    out = Json();
    if (!parser.Value(out, 0)) return false;
    parser.Space();
    return parser.p == parser.end;
}

std::string ToHex(const uint8_t* data, size_t size) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < size; ++i) { out += digits[data[i] >> 4]; out += digits[data[i] & 15]; }
    return out;
}

static std::vector<uint8_t> FromHex(const std::string& hex) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2) out.push_back(uint8_t(std::strtoul(hex.substr(i, 2).c_str(), nullptr, 16)));
    return out;
}

std::string RandomHex(size_t bytes) {
    std::random_device device;
    std::vector<uint8_t> data(bytes);
    for (uint8_t& b : data) b = uint8_t(device());
    return ToHex(data.data(), data.size());
}

static const char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string ToBase64(const std::vector<uint8_t>& data) {
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    for (size_t i = 0; i < data.size(); i += 3) {
        const size_t n = data.size() - i;
        const uint32_t v = uint32_t(data[i]) << 16 | (n > 1 ? uint32_t(data[i + 1]) << 8 : 0) | (n > 2 ? data[i + 2] : 0);
        out += kBase64[v >> 18]; out += kBase64[v >> 12 & 63];
        out += n > 1 ? kBase64[v >> 6 & 63] : '='; out += n > 2 ? kBase64[v & 63] : '=';
    }
    return out;
}

bool FromBase64(const std::string& text, std::vector<uint8_t>& out) {
    out.clear();
    uint32_t v = 0;
    int bits = 0;
    for (const char c : text) {
        if (c == '=') break;
        const char* at = c ? std::char_traits<char>::find(kBase64, 64, c) : nullptr;
        if (!at) return false;
        v = v << 6 | uint32_t(at - kBase64);
        if ((bits += 6) >= 8) { bits -= 8; out.push_back(uint8_t(v >> bits)); }
    }
    return true;
}

std::string PasswordKey(const std::string& password, const std::string& saltHex) {
    const std::vector<uint8_t> salt = FromHex(saltHex);
    uint8_t key[32];
    CryptoPP::PKCS5_PBKDF2_HMAC<CryptoPP::SHA256> kdf;
    kdf.DeriveKey(key, sizeof(key), 0, reinterpret_cast<const uint8_t*>(password.data()), password.size(),
                  salt.data(), salt.size(), 100000);
    return ToHex(key, sizeof(key));
}

std::string DoorOf(const std::string& caravanId) {
    const std::string text = "door" + caravanId;
    uint8_t digest[32];
    CryptoPP::SHA256().CalculateDigest(digest, reinterpret_cast<const uint8_t*>(text.data()), text.size());
    return ToHex(digest, 8);
}

std::string PasswordProof(const std::string& keyHex, const std::string& nonceHex) {
    const std::vector<uint8_t> key = FromHex(keyHex), nonce = FromHex(nonceHex);
    CryptoPP::HMAC<CryptoPP::SHA256> mac(key.data(), key.size());
    uint8_t digest[32];
    mac.CalculateDigest(digest, nonce.data(), nonce.size());
    return ToHex(digest, sizeof(digest));
}

} // namespace FfccOnline
