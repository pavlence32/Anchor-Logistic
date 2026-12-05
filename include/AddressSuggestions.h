#pragma once

#include <string>
#include <cstdint>
#include <vector>

#include "models.h"

struct AddressSuggestion {
    std::string label;
    Coordinates coordinates;
    // Уточнение для списка, не часть сохраняемого адреса (организация/регион).
    std::string detail;
    std::string osm_type;
    std::int64_t osm_id = 0;
    std::string house_number;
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
    // Только после выбора места, не для каждого изменения поискового запроса.
    static AddressSearchResult localizeRussian(const AddressSuggestion& source,
        const std::string& base_url = "https://nominatim.openstreetmap.org");
    static AddressSearchResult parseRussianResponse(const std::string& body,
        const AddressSuggestion& source);
    // Слова запроса сопоставляются независимо от порядка и регистра.
    static bool matches(const std::string& query, const std::string& address);
};
