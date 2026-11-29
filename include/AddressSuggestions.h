#pragma once

#include <string>
#include <vector>

#include "models.h"

struct AddressSuggestion {
    std::string label;
    Coordinates coordinates;
};

struct AddressSearchResult {
    std::vector<AddressSuggestion> addresses;
    std::string error;
};

class AddressSuggestions {
public:
    // Photon поддерживает поиск по неполному адресу, в отличие от Nominatim.
    static AddressSearchResult search(const std::string& query,
        const std::string& base_url = "https://photon.komoot.io");
    static AddressSearchResult parseResponse(const std::string& body);
    // Слова запроса сопоставляются независимо от порядка и регистра.
    static bool matches(const std::string& query, const std::string& address);
};
