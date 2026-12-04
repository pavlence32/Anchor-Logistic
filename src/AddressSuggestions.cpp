#include "AddressSuggestions.h"
#include "GeocodingService.h"

#include <algorithm>
#include <cmath>
#include <codecvt>
#include <locale>
#include <regex>
#include <sstream>
#include <map>
#include <mutex>
#include <utility>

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

std::string textProperty(const nlohmann::json& properties, const char* key) {
    const auto found = properties.find(key);
    if (found == properties.end() || !found->is_string()) return {};
    // Убираем лишние пробелы, но не меняем местные названия и диакритику.
    std::istringstream words(found->get<std::string>());
    std::string result, word;
    while (words >> word) {
        if (!result.empty()) result += ' ';
        result += word;
    }
    return result;
}

std::string addressLabel(const nlohmann::json& properties) {
    auto city = textProperty(properties, "city");
    if (city.empty()) city = textProperty(properties, "locality");
    const auto street = textProperty(properties, "street");
    const auto house = textProperty(properties, "housenumber");
    const auto name = textProperty(properties, "name");
    const auto state = textProperty(properties, "state");
    const auto country = textProperty(properties, "country");
    std::vector<std::string> parts;
    const auto append = [&](const std::string& part) {
        if (part.empty()) return;
        const auto key = normalize(part);
        if (std::none_of(parts.begin(), parts.end(), [&](const std::string& existing) {
                return normalize(existing) == key;
            })) parts.push_back(part);
    };

    append(city);
    // Для самой улицы или населённого пункта Photon может вернуть только name.
    // Когда улица известна, name часто обозначает магазин/организацию, а не адрес.
    std::string line = street.empty() ? name : street;
    if (!house.empty() && line != house) {
        if (!line.empty()) line += ' ';
        line += house;
    }
    append(line);
    // Регион полезен для адреса без населённого пункта. Микрорайон и индекс
    // не подмешиваем к обычному адресу города, улицы и дома.
    if (city.empty()) {
        if (line.empty()) append(textProperty(properties, "district"));
        append(state);
    }
    append(country);
    std::string label;
    for (const auto& part : parts) {
        if (!label.empty()) label += ", ";
        label += part;
    }
    return label;
}

std::string addressDetail(const nlohmann::json& properties) {
    const auto city = textProperty(properties, "city");
    const auto street = textProperty(properties, "street");
    const auto name = textProperty(properties, "name");
    const auto state = textProperty(properties, "state");
    std::string detail;
    if (!street.empty() && !name.empty() && normalize(name) != normalize(street) &&
        normalize(name) != normalize(city)) detail = name;
    if (!city.empty() && !state.empty() && normalize(state) != normalize(city)) {
        if (!detail.empty()) detail += " · ";
        detail += state;
    }
    return detail;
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
        const auto label = addressLabel(properties);
        if (label.empty()) continue;
        const auto duplicate = std::find_if(result.addresses.begin(), result.addresses.end(),
            [&](const AddressSuggestion& item) {
                return item.label == label && item.coordinates.longitude == lon &&
                       item.coordinates.latitude == lat;
            });
        if (duplicate == result.addresses.end()) {
            AddressSuggestion suggestion{label, Coordinates(lon, lat), addressDetail(properties)};
            suggestion.house_number = textProperty(properties, "housenumber");
            const auto type = textProperty(properties, "osm_type");
            if ((type == "N" || type == "W" || type == "R") &&
                properties.contains("osm_id") && properties["osm_id"].is_number_integer()) {
                suggestion.osm_type = type;
                suggestion.osm_id = properties["osm_id"].get<std::int64_t>();
            }
            result.addresses.push_back(std::move(suggestion));
        }
    }
    return result;
}

AddressSearchResult AddressSuggestions::parseRussianResponse(const std::string& body,
                                                            const AddressSuggestion& source) {
    const std::string error = "Русское название недоступно. Оставлен исходный адрес.";
    if (source.osm_id <= 0 || (source.osm_type != "N" && source.osm_type != "W" && source.osm_type != "R"))
        return {{}, error};
    const auto json = nlohmann::json::parse(body, nullptr, false);
    if (!json.is_array()) return {{}, error};
    const std::string type = source.osm_type == "N" ? "node" :
                             source.osm_type == "W" ? "way" : "relation";
    for (const auto& place : json) {
        if (!place.is_object() || !place.contains("osm_id") ||
            !place["osm_id"].is_number_integer() || place["osm_id"].get<std::int64_t>() != source.osm_id ||
            textProperty(place, "osm_type") != type || !place.contains("address") ||
            !place["address"].is_object()) continue;
        const auto& address = place["address"];
        const auto first = [&](std::initializer_list<const char*> keys) {
            for (const char* key : keys) {
                auto text = textProperty(address, key);
                if (!text.empty()) return text;
            }
            return std::string{};
        };
        auto house = first({"house_number"});
        if (house.empty()) house = source.house_number;
        const nlohmann::json properties = {
            {"city", first({"city", "town", "village", "hamlet", "municipality", "locality"})},
            {"street", first({"road", "pedestrian", "residential", "footway", "path"})},
            {"housenumber", house},
            {"name", textProperty(place, "name")},
            {"state", first({"state", "region"})},
            {"country", first({"country"})}
        };
        if (properties["city"] == "" && properties["street"] == "" && properties["name"] == "")
            continue;
        AddressSuggestion localized = source;
        localized.label = addressLabel(properties);
        localized.detail = addressDetail(properties);
        // Переводим именно выбранный OSM-объект, не ищем новый адрес и не
        // заменяем точные координаты Photon центром другого объекта.
        return {{std::move(localized)}, {}};
    }
    return {{}, error};
}

AddressSearchResult AddressSuggestions::localizeRussian(const AddressSuggestion& source,
                                                       const std::string& base_url) {
    const std::string error = "Не удалось получить русское название. Оставлен исходный адрес.";
    if (source.osm_id <= 0 || (source.osm_type != "N" && source.osm_type != "W" && source.osm_type != "R"))
        return {{}, error};
    // Один запрос только для выбранного места. Кэш исключает повторные запросы
    // при выборе того же объекта; Nominatim не используется для автодополнения.
    static std::mutex mutex;
    static std::map<std::string, AddressSuggestion> cache;
    std::lock_guard<std::mutex> lock(mutex);
    const auto key = base_url + "/" + source.osm_type + std::to_string(source.osm_id) + "/" + source.house_number;
    const auto cached = cache.find(key);
    if (cached != cache.end()) {
        auto localized = source;
        localized.label = cached->second.label;
        localized.detail = cached->second.detail;
        return {{std::move(localized)}, {}};
    }
    GeocodingService::waitForRequestSlot(base_url, std::chrono::seconds(1));
    httplib::Client client(base_url);
    client.set_connection_timeout(3, 0);
    client.set_read_timeout(3, 0);
    const auto response = client.Get(
        "/lookup?osm_ids=" + source.osm_type + std::to_string(source.osm_id) +
        "&format=jsonv2&addressdetails=1&accept-language=ru",
        {{"User-Agent", GeocodingService::default_user_agent}, {"Accept", "application/json"},
         {"Accept-Language", "ru"}});
    if (!response || response->status != 200) return {{}, error};
    auto result = parseRussianResponse(response->body, source);
    if (!result.addresses.empty()) {
        if (cache.size() >= 256) cache.erase(cache.begin());
        cache.emplace(key, result.addresses.front());
    }
    return result;
}

AddressSearchResult AddressSuggestions::search(const std::string& query, const std::string& base_url) {
    httplib::Client client(base_url);
    client.set_connection_timeout(3, 0);
    client.set_read_timeout(3, 0);
    const auto response = client.Get(
        "/api/?q=" + GeocodingService::urlEncode(query) +
        "&limit=7&lang=default",
        {{"User-Agent", GeocodingService::default_user_agent}, {"Accept", "application/json"}});
    if (!response || response->status != 200)
        return {{}, "Подсказки недоступны. Можно ввести адрес вручную."};
    auto result = parseResponse(response->body);
    // Точные частичные совпадения выше нечётких результатов геосервиса.
    std::stable_partition(result.addresses.begin(), result.addresses.end(),
        [&](const AddressSuggestion& item) { return matches(query, item.label + " " + item.detail); });
    return result;
}
