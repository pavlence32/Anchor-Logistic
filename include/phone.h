#pragma once

#include <stdexcept>
#include <string>

inline std::string normalizePhone(const std::string& phone) {
    std::string digits;
    for (unsigned char c : phone) {
        if (c >= '0' && c <= '9') {
            digits += static_cast<char>(c);
        } else if (c != '+' && c != ' ' && c != '(' && c != ')' &&
                   c != '-' && c != '\t' && c != '\r' && c != '\n') {
            throw std::invalid_argument("Телефон должен содержать цифры, а не буквы");
        }
    }
    if (digits.empty())
        throw std::invalid_argument("Введите номер телефона");
    // Международные префиксы +375 и 00375 обозначают один номер.
    if (digits.size() > 2 && digits.compare(0, 2, "00") == 0)
        digits.erase(0, 2);
    return digits;
}
