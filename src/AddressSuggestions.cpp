#include "AddressSuggestions.h"
#include "GeocodingService.h"

#include <algorithm>
#include <cmath>
#include <codecvt>
#include <locale>
#include <regex>
#include <sstream>

#include <httplib.h>
#include <nlohmann/json.hpp>

namespace {

std::wstring normalize(const std::string& text) {
    std::wstring_convert<std::codecvt_utf8<wchar_t>> converter;
    std::wstring result = converter.from_bytes(text);
    for (wchar_t& c : result) {
        if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
        if (c >= L'А' && c <= L'Я') c += L'а' - L'А';
        if (c == L'Ё' || c == L'ё') c = L'е';
        if (c == L'І') c = L'і';
        if (c == L'Ў') c = L'ў';
        if (c == L',' || c == L';') c = L' ';
    }
    return result;
}

std::wstring escapeRegex(const std::wstring& word) {
    std::wstring result;
    for (wchar_t c : word) {
        if (std::wstring(L"\\.^$|()[]{}*+?").find(c) != std::wstring::npos)
            result += L'\\';
        result += c;
    }
    return result;
}

} // namespace

bool AddressSuggestions::matches(const std::string& query, const std::string& address) {
    try {
        const std::wstring normalized = normalize(address);
        std::wistringstream words(normalize(query));
        std::wstring word;
        bool has_word = false;
        while (words >> word) {
            has_word = true;
            if (!std::regex_search(normalized, std::wregex(escapeRegex(word))))
                return false;
        }
        return has_word;
    } catch (const std::exception&) {
        return false;
    }
}

AddressSearchResult AddressSuggestions::parseResponse(const std::string& body) {
    AddressSearchResult result;
    const auto json = nlohmann::json::parse(body, nullptr, false);
    if (!json.is_object() || !json.contains("features") || !json["features"].is_array()) {
        result.error = "Некорректный ответ сервиса подсказок";
        return result;
    }
    for (const auto& feature : json["features"]) {
        if (!feature.is_object() || !feature.contains("properties") ||
            !feature["properties"].is_object() || !feature.contains("geometry") ||
            !feature["geometry"].is_object()) continue;
        const auto& properties = feature["properties"];
        const auto& geometry = feature["geometry"];
        if (!geometry.contains("coordinates") || !geometry["coordinates"].is_array()) continue;
        const auto& coords = geometry["coordinates"];
        if (coords.size() < 2 || !coords[0].is_number() || !coords[1].is_number()) continue;
        const double lon = coords[0].get<double>(), lat = coords[1].get<double>();
        if (!std::isfinite(lon) || !std::isfinite(lat) ||
            std::abs(lon) > 180 || std::abs(lat) > 90) continue;
        std::vector<std::string> parts;
        for (const char* key : {"city", "district", "street", "housenumber", "name", "state", "country"}) {
            if (!properties.contains(key) || !properties[key].is_string()) continue;
            const auto part = properties[key].get<std::string>();
            if (!part.empty() && std::find(parts.begin(), parts.end(), part) == parts.end())
                parts.push_back(part);
        }
        std::string label;
        for (const auto& part : parts) {
            if (!label.empty()) label += ", ";
            label += part;
        }
        if (label.empty()) continue;
        const auto duplicate = std::find_if(result.addresses.begin(), result.addresses.end(),
            [&](const AddressSuggestion& item) { return item.label == label; });
        if (duplicate == result.addresses.end())
            result.addresses.push_back({label, Coordinates(lon, lat)});
    }
    return result;
}

AddressSearchResult AddressSuggestions::search(const std::string& query, const std::string& base_url) {
    httplib::Client client(base_url);
    client.set_connection_timeout(3, 0);
    client.set_read_timeout(3, 0);
    const auto response = client.Get(
        "/api/?q=" + GeocodingService::urlEncode(query) +
        "&limit=7&bbox=23.17,51.26,32.78,56.18&lat=53.9045&lon=27.5615",
        {{"User-Agent", GeocodingService::default_user_agent}, {"Accept", "application/json"}});
    if (!response || response->status != 200)
        return {{}, "Подсказки недоступны. Можно ввести адрес вручную."};
    auto result = parseResponse(response->body);
    // Точные частичные совпадения выше нечётких результатов геосервиса.
    std::stable_partition(result.addresses.begin(), result.addresses.end(),
        [&](const AddressSuggestion& item) { return matches(query, item.label); });
    return result;
}
