#include "TrackingService.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <utility>

#include <httplib.h>
#include <nlohmann/json.hpp>

namespace {

constexpr int kAlreadyRegisteredErrorCode = -18019901;

std::string trimWhitespace(const std::string& text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

std::string jsonStringOrEmpty(const nlohmann::json& obj, const char* key) {
    if (!obj.is_object() || !obj.contains(key)) return {};
    const auto& value = obj.at(key);
    return value.is_string() ? trimWhitespace(value.get<std::string>()) : std::string{};
}

std::string formatEventTimestamp(const std::string& iso) {
    if (iso.size() < 16) return iso;
    std::string formatted = iso.substr(0, 16);
    if (formatted[10] == 'T') formatted[10] = ' ';
    return formatted;
}

std::string formatEventSummary(const nlohmann::json& event_obj) {
    if (!event_obj.is_object()) return {};
    const std::string description = jsonStringOrEmpty(event_obj, "description");
    std::string location;
    if (event_obj.contains("address") && event_obj.at("address").is_object()) {
        const auto& addr = event_obj.at("address");
        const std::string city = jsonStringOrEmpty(addr, "city");
        const std::string country = jsonStringOrEmpty(addr, "country");
        if (!city.empty() && !country.empty()) location = city + ", " + country;
        else if (!city.empty()) location = city;
        else if (!country.empty()) location = country;
    } else {
        location = jsonStringOrEmpty(event_obj, "location");
    }
    const std::string time_str = formatEventTimestamp(jsonStringOrEmpty(event_obj, "time_iso"));

    std::string summary;
    if (!time_str.empty()) summary += time_str;
    if (!location.empty()) {
        if (!summary.empty()) summary += " | ";
        summary += location;
    }
    if (!description.empty()) {
        if (!summary.empty()) summary += " — ";
        summary += description;
    }
    return summary;
}

int parseWeightKg(const nlohmann::json& track_info) {
    if (!track_info.is_object() || !track_info.contains("misc_info")) return 0;
    const auto& misc = track_info.at("misc_info");
    if (!misc.is_object()) return 0;
    std::string raw = jsonStringOrEmpty(misc, "weight_raw");
    if (raw.empty()) raw = jsonStringOrEmpty(misc, "weight");
    if (raw.empty()) return 0;
    try {
        std::size_t consumed = 0;
        double value = std::stod(raw, &consumed);
        if (value <= 0.0) return 0;
        std::string unit = trimWhitespace(raw.substr(consumed));
        for (char& c : unit) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        if (unit == "g" || unit == "г") value /= 1000.0;
        const int rounded = static_cast<int>(std::ceil(value));
        return std::clamp(rounded, 1, 50);
    } catch (const std::exception&) {
        return 0;
    }
}

std::string extractRejectedError(const nlohmann::json& rejected_item, int& code_out) {
    code_out = 0;
    if (!rejected_item.is_object() || !rejected_item.contains("error"))
        return "Трек-номер отклонён сервисом 17TRACK";
    const auto& err = rejected_item.at("error");
    if (!err.is_object()) return "Трек-номер отклонён сервисом 17TRACK";
    if (err.contains("code") && err.at("code").is_number_integer())
        code_out = err.at("code").get<int>();
    const std::string msg = jsonStringOrEmpty(err, "message");
    return msg.empty() ? "Трек-номер отклонён сервисом 17TRACK" : msg;
}

}  // namespace

TrackingService::TrackingService(std::string api_key,
                                 std::string base_url,
                                 int timeout_seconds,
                                 std::string user_agent)
    : api_key_(trimWhitespace(api_key)),
      base_url_(std::move(base_url)),
      timeout_seconds_(timeout_seconds),
      user_agent_(std::move(user_agent))
{
    if (base_url_.empty())
        throw std::invalid_argument("Адрес 17TRACK API не должен быть пустым");
    if (timeout_seconds_ <= 0)
        throw std::invalid_argument("Таймаут 17TRACK должен быть положительным");
    if (user_agent_.empty())
        throw std::invalid_argument("User-Agent не должен быть пустым");
}

std::string TrackingService::envApiKey() {
    const char* raw = std::getenv(api_key_env_var);
    return raw ? trimWhitespace(raw) : std::string{};
}

bool TrackingService::isConfigured() const {
    return !api_key_.empty();
}

std::string TrackingService::lastError() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_error_;
}

void TrackingService::setError(std::string message) {
    std::lock_guard<std::mutex> lock(mutex_);
    last_error_ = std::move(message);
}

std::string TrackingService::statusLabel(const std::string& status) {
    if (status == "Delivered") return "Доставлен";
    if (status == "InTransit") return "В пути";
    if (status == "InfoReceived") return "Информация получена";
    if (status == "OutForDelivery") return "Выдан курьеру";
    if (status == "AvailableForPickup") return "Ожидает в пункте выдачи";
    if (status == "DeliveryFailure") return "Неудачная попытка доставки";
    if (status == "Exception") return "Проблема с доставкой";
    if (status == "Expired") return "Срок отслеживания истёк";
    return "Ожидает данных";
}

bool TrackingService::parseRegisterResponse(const std::string& body, std::string& error_out) {
    error_out.clear();
    const nlohmann::json doc = nlohmann::json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) {
        error_out = "Некорректный JSON от 17TRACK";
        return false;
    }
    const int code = doc.value("code", -1);
    if (code != 0) {
        const std::string msg = jsonStringOrEmpty(doc, "msg");
        error_out = msg.empty()
            ? ("Ошибка 17TRACK API (код " + std::to_string(code) + ")")
            : ("Ошибка 17TRACK API: " + msg);
        return false;
    }
    if (!doc.contains("data") || !doc.at("data").is_object()) {
        error_out = "Ответ 17TRACK не содержит секции data";
        return false;
    }
    const auto& data = doc.at("data");
    if (data.contains("accepted") && data.at("accepted").is_array() &&
        !data.at("accepted").empty()) {
        return true;
    }
    if (data.contains("rejected") && data.at("rejected").is_array() &&
        !data.at("rejected").empty()) {
        int err_code = 0;
        const std::string err_msg = extractRejectedError(data.at("rejected").front(), err_code);
        if (err_code == kAlreadyRegisteredErrorCode) return true;
        error_out = err_msg;
        return false;
    }
    error_out = "Сервис 17TRACK не принял трек-номер";
    return false;
}

bool TrackingService::parseTrackInfoResponse(const std::string& body,
                                             TrackingInfo& out,
                                             std::string& error_out) {
    error_out.clear();
    out = TrackingInfo{};
    const nlohmann::json doc = nlohmann::json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) {
        error_out = "Некорректный JSON от 17TRACK";
        return false;
    }
    const int code = doc.value("code", -1);
    if (code != 0) {
        const std::string msg = jsonStringOrEmpty(doc, "msg");
        error_out = msg.empty()
            ? ("Ошибка 17TRACK API (код " + std::to_string(code) + ")")
            : ("Ошибка 17TRACK API: " + msg);
        return false;
    }
    if (!doc.contains("data") || !doc.at("data").is_object()) {
        error_out = "Ответ 17TRACK не содержит секции data";
        return false;
    }
    const auto& data = doc.at("data");
    if (!data.contains("accepted") || !data.at("accepted").is_array() ||
        data.at("accepted").empty()) {
        if (data.contains("rejected") && data.at("rejected").is_array() &&
            !data.at("rejected").empty()) {
            int err_code = 0;
            error_out = extractRejectedError(data.at("rejected").front(), err_code);
            return false;
        }
        error_out = "Данные по трек-номеру не найдены в 17TRACK";
        return false;
    }

    const auto& item = data.at("accepted").front();
    if (!item.is_object()) {
        error_out = "Некорректный формат элемента трекинга 17TRACK";
        return false;
    }

    out.status = "NotFound";
    if (item.contains("track_info") && item.at("track_info").is_object()) {
        const auto& info = item.at("track_info");
        if (info.contains("latest_status") && info.at("latest_status").is_object()) {
            const std::string st = jsonStringOrEmpty(info.at("latest_status"), "status");
            if (!st.empty()) out.status = st;
        }
        if (info.contains("latest_event") && info.at("latest_event").is_object()) {
            out.last_event = formatEventSummary(info.at("latest_event"));
        }
        if (info.contains("tracking") && info.at("tracking").is_object()) {
            const auto& tracking = info.at("tracking");
            if (tracking.contains("providers") && tracking.at("providers").is_array() &&
                !tracking.at("providers").empty()) {
                const auto& first_provider = tracking.at("providers").front();
                if (first_provider.is_object()) {
                    if (first_provider.contains("provider") &&
                        first_provider.at("provider").is_object()) {
                        out.carrier = jsonStringOrEmpty(first_provider.at("provider"), "name");
                    }
                    if (out.last_event.empty() && first_provider.contains("events") &&
                        first_provider.at("events").is_array() &&
                        !first_provider.at("events").empty()) {
                        out.last_event = formatEventSummary(first_provider.at("events").front());
                    }
                }
            }
        }
        out.weight_kg = parseWeightKg(info);
    }

    if (out.carrier.empty() && item.contains("carrier") &&
        item.at("carrier").is_number_integer()) {
        const int carrier_code = item.at("carrier").get<int>();
        if (carrier_code > 0) out.carrier = "Перевозчик #" + std::to_string(carrier_code);
    }

    out.delivered = (out.status == "Delivered");
    return true;
}

bool TrackingService::postJson(const std::string& path,
                               const std::string& request_body,
                               std::string& response_body) {
    response_body.clear();
    if (!isConfigured()) {
        setError("API-ключ 17TRACK не задан (переменная окружения TRACK17_API_KEY)");
        return false;
    }

    httplib::Client client(base_url_);
    client.set_connection_timeout(timeout_seconds_, 0);
    client.set_read_timeout(timeout_seconds_, 0);

    const httplib::Headers headers = {
        {"17token", api_key_},
        {"Accept", "application/json"},
        {"User-Agent", user_agent_}
    };

    const httplib::Result result = client.Post(path, headers, request_body, "application/json");
    if (!result) {
        setError("Не удалось подключиться к 17TRACK: " + httplib::to_string(result.error()));
        return false;
    }
    if (result->status != 200) {
        setError("17TRACK вернул HTTP-код " + std::to_string(result->status));
        return false;
    }
    response_body = result->body;
    return true;
}

bool TrackingService::registerTracking(const std::string& tracking_number) {
    const std::string trimmed = trimWhitespace(tracking_number);
    if (trimmed.empty()) {
        setError("Трек-номер не должен быть пустым");
        return false;
    }

    const std::string payload =
        nlohmann::json::array({nlohmann::json::object({{"number", trimmed}})}).dump();
    std::string response;
    if (!postJson("/track/v2.2/register", payload, response)) return false;

    std::string error;
    if (!parseRegisterResponse(response, error)) {
        setError(std::move(error));
        return false;
    }
    setError({});
    return true;
}

bool TrackingService::getTrackingInfo(const std::string& tracking_number, TrackingInfo& out) {
    const std::string trimmed = trimWhitespace(tracking_number);
    if (trimmed.empty()) {
        setError("Трек-номер не должен быть пустым");
        return false;
    }

    const std::string payload =
        nlohmann::json::array({nlohmann::json::object({{"number", trimmed}})}).dump();
    std::string response;
    if (!postJson("/track/v2.2/gettrackinfo", payload, response)) return false;

    std::string error;
    if (!parseTrackInfoResponse(response, out, error)) {
        setError(std::move(error));
        return false;
    }
    setError({});
    return true;
}
