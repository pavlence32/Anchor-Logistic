#pragma once

#include <string>

struct ClientCredentials {
    int client_id = 0;
    std::string login;
    std::string password_hash;
};

namespace auth {
// Логины сравниваются без учёта регистра ASCII; пароли — побайтно.
std::string normalizeLogin(const std::string& login);
void validatePassword(const std::string& password);
std::string hashPassword(const std::string& password);
bool verifyPassword(const std::string& password, const std::string& encoded);
void clearPassword(std::string& password);
}
