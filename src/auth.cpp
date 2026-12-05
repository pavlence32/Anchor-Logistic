#include "auth.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <array>
#include <stdexcept>

namespace {
constexpr int iterations = 600000;
using Salt = std::array<unsigned char, 16>;
using Digest = std::array<unsigned char, 32>;

std::string hex(const unsigned char* bytes, std::size_t size) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(size * 2);
    for (std::size_t i = 0; i < size; ++i) {
        result += digits[bytes[i] >> 4];
        result += digits[bytes[i] & 15];
    }
    return result;
}

bool unhex(const std::string& text, unsigned char* out, std::size_t size) {
    if (text.size() != size * 2) return false;
    auto digit = [](char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < size; ++i) {
        const int hi = digit(text[2 * i]);
        const int lo = digit(text[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<unsigned char>(hi * 16 + lo);
    }
    return true;
}

Digest derive(const std::string& password, const Salt& salt) {
    Digest digest{};
    if (PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()),
                         salt.data(), static_cast<int>(salt.size()), iterations,
                         EVP_sha256(), static_cast<int>(digest.size()), digest.data()) != 1)
        throw std::runtime_error("Не удалось обработать пароль");
    return digest;
}
}

std::string auth::normalizeLogin(const std::string& login) {
    if (login.size() < 3 || login.size() > 32)
        throw std::invalid_argument("Логин: от 3 до 32 символов");
    std::string result;
    for (unsigned char c : login) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
            throw std::invalid_argument("Логин: латинские буквы, цифры, точка, дефис или _");
        result += static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    }
    return result;
}

void auth::validatePassword(const std::string& password) {
    if (password.size() < 8 || password.size() > 128)
        throw std::invalid_argument("Пароль: от 8 до 128 байт (для латиницы — символов)");
}

std::string auth::hashPassword(const std::string& password) {
    validatePassword(password);
    Salt salt{};
    if (RAND_bytes(salt.data(), static_cast<int>(salt.size())) != 1)
        throw std::runtime_error("Не удалось создать соль пароля");
    auto digest = derive(password, salt);
    const auto encoded = "pbkdf2-sha256$600000$" + hex(salt.data(), salt.size()) +
                         "$" + hex(digest.data(), digest.size());
    OPENSSL_cleanse(digest.data(), digest.size());
    return encoded;
}

bool auth::verifyPassword(const std::string& password, const std::string& encoded) {
    if (password.size() < 8 || password.size() > 128) return false;
    const std::string prefix = "pbkdf2-sha256$600000$";
    Salt salt{};
    Digest expected{};
    // Даже для неизвестного логина выполняем PBKDF2 (не раскрываем его наличия).
    const bool valid = encoded.size() == prefix.size() + 32 + 1 + 64 &&
        encoded.compare(0, prefix.size(), prefix) == 0 &&
        encoded[prefix.size() + 32] == '$' &&
        unhex(encoded.substr(prefix.size(), 32), salt.data(), salt.size()) &&
        unhex(encoded.substr(prefix.size() + 33), expected.data(), expected.size());
    auto actual = derive(password, salt);
    const bool matches = CRYPTO_memcmp(actual.data(), expected.data(), actual.size()) == 0;
    OPENSSL_cleanse(actual.data(), actual.size());
    return valid && matches;
}

void auth::clearPassword(std::string& password) {
    if (!password.empty()) OPENSSL_cleanse(password.data(), password.size());
    password.clear();
}
