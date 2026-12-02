#include "Ship24Client.h"

#include <cctype>
#include <cstdlib>
#include <ctime>
#include <stdexcept>
#include <string>

#include <httplib.h>
#include <nlohmann/json.hpp>

namespace {

using json = nlohmann::json;

std::string trim(const std::string& value) {
    std::size_t begin = 0;
    while (begin < value.size() &&
           std::isspace(static_cast<unsigned char>(value[begin])) != 0) {
        ++begin;
    }
    std::size_t end = value.size();
    while (end > begin &&
           std::isspace(static_cast<unsigned char>(value[end - 1])) != 0) {
        --end;
    }
    return value.substr(begin, end - begin);
}

std::string readString(const json& object, const char* key) {
    if (!object.is_object()) {
        return {};
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_string()) {
        return {};
    }
    return it->get<std::string>();
}

int readInt(const json& object, const char* key, int fallback) {
    if (!object.is_object()) {
        return fallback;
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number_integer()) {
        return fallback;
    }
    return it->get<int>();
}

std::string readCourierCode(const json& object) {
    if (!object.is_object()) {
        return {};
    }
    const auto it = object.find("courierCode");
    if (it == object.end()) {
        return {};
    }
    if (it->is_string()) {
        return it->get<std::string>();
    }
    if (it->is_array()) {
        std::string result;
        for (const auto& item : *it) {
            if (!item.is_string()) {
                continue;
            }
            if (!result.empty()) {
                result += ", ";
            }
            result += item.get<std::string>();
        }
        return result;
    }
    return {};
}

std::string encodePathSegment(const std::string& value) {
    static const char* hex = "0123456789ABCDEF";
    std::string result;
    result.reserve(value.size());
    for (unsigned char ch : value) {
        if (std::isalnum(ch) != 0 || ch == '-' || ch == '_' || ch == '.' ||
            ch == '~') {
            result.push_back(static_cast<char>(ch));
        } else {
            result.push_back('%');
            result.push_back(hex[(ch >> 4) & 0x0F]);
            result.push_back(hex[ch & 0x0F]);
        }
    }
    return result;
}

bool isLoopbackHttp(const std::string& url) {
    static const std::string prefix = "http://";
    if (url.rfind(prefix, 0) != 0) {
        return false;
    }

    std::string authority = url.substr(prefix.size());
    const std::size_t authority_end = authority.find_first_of("/?#");
    if (authority_end != std::string::npos) {
        authority.resize(authority_end);
    }
    // Учётные данные в URL не нужны и могут маскировать настоящий хост.
    if (authority.empty() || authority.find('@') != std::string::npos) {
        return false;
    }

    const std::size_t colon = authority.find(':');
    const std::string host = authority.substr(0, colon);
    return host == "127.0.0.1" || host == "localhost";
}

bool baseUrlAllowed(const std::string& url) {
    return url.rfind("https://", 0) == 0 || isLoopbackHttp(url);
}

std::time_t timegmPortable(std::tm* tm) {
#if defined(_WIN32)
    return _mkgmtime(tm);
#else
    return timegm(tm);
#endif
}

struct HttpResponse {
    bool transport_ok = false;
    int status = 0;
    std::string body;
    int retry_after_seconds = 0;
    httplib::Error transport_error = httplib::Error::Unknown;
};

HttpResponse performRequest(const std::string& api_key,
                            const std::string& base_url,
                            int timeout_seconds,
                            const std::string& method,
                            const std::string& path,
                            const std::string& body) {
    HttpResponse response;

    httplib::Client client(base_url);
    if (!client.is_valid()) {
        response.transport_error = httplib::Error::Connection;
        return response;
    }

    client.set_connection_timeout(timeout_seconds, 0);
    client.set_read_timeout(timeout_seconds, 0);
    client.set_write_timeout(timeout_seconds, 0);
    client.set_follow_location(false);
    if (base_url.rfind("https://", 0) == 0) {
        client.enable_server_certificate_verification(true);
    }

    httplib::Headers headers = {
        {"Authorization", "Bearer " + api_key},
        {"Accept", "application/json"},
    };

    httplib::Result result;
    if (method == "POST") {
        result = client.Post(path, headers, body, "application/json");
    } else {
        result = client.Get(path, headers);
    }

    if (!result) {
        response.transport_error = result.error();
        return response;
    }

    response.transport_ok = true;
    response.status = result->status;
    response.body = result->body;
    const std::string retry_after = result->get_header_value("Retry-After");
    if (!retry_after.empty()) {
        try {
            response.retry_after_seconds = std::stoi(retry_after);
        } catch (const std::exception&) {
            response.retry_after_seconds = 0;
        }
    }
    return response;
}

}  // namespace

Ship24Client::Ship24Client(std::string api_key, std::string base_url,
                           int timeout_seconds)
    : api_key_(trim(std::move(api_key))),
      base_url_(std::move(base_url)),
      timeout_seconds_(timeout_seconds > 0 ? timeout_seconds : 15) {
    while (!base_url_.empty() && base_url_.back() == '/') {
        base_url_.pop_back();
    }
}

std::string Ship24Client::apiKeyFromEnvironment() {
    const char* value = std::getenv(api_key_env);
    return value != nullptr ? trim(value) : std::string();
}

bool Ship24Client::parseOccurrenceDatetime(const std::string& text,
                                           std::time_t& out) {
    const std::string value = trim(text);
    if (value.size() < 10) {
        return false;
    }

    auto digits = [&](std::size_t start, std::size_t count, int& result) {
        if (start + count > value.size()) {
            return false;
        }
        int number = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const char ch = value[start + i];
            if (std::isdigit(static_cast<unsigned char>(ch)) == 0) {
                return false;
            }
            number = number * 10 + (ch - '0');
        }
        result = number;
        return true;
    };

    int year = 0;
    int month = 0;
    int day = 0;
    if (!digits(0, 4, year) || value[4] != '-' || !digits(5, 2, month) ||
        value[7] != '-' || !digits(8, 2, day)) {
        return false;
    }

    int hour = 0;
    int minute = 0;
    int second = 0;
    std::size_t position = 10;
    if (position < value.size() &&
        (value[position] == 'T' || value[position] == 't' ||
         value[position] == ' ')) {
        ++position;
        if (position + 8 > value.size() || !digits(position, 2, hour) ||
            value[position + 2] != ':' ||
            !digits(position + 3, 2, minute) ||
            value[position + 5] != ':' ||
            !digits(position + 6, 2, second)) {
            return false;
        }
        position += 8;
    }

    // Дробные доли секунды не влияют на отображаемое время.
    if (position < value.size() && value[position] == '.') {
        ++position;
        while (position < value.size() &&
               std::isdigit(static_cast<unsigned char>(value[position])) != 0) {
            ++position;
        }
    }

    int offset_seconds = 0;
    if (position < value.size()) {
        const char zone = value[position];
        if (zone == 'Z' || zone == 'z') {
            ++position;
        } else if (zone == '+' || zone == '-') {
            const int sign = zone == '+' ? 1 : -1;
            ++position;
            int offset_hour = 0;
            int offset_minute = 0;
            if (position + 5 > value.size() ||
                !digits(position, 2, offset_hour) ||
                value[position + 2] != ':' ||
                !digits(position + 3, 2, offset_minute)) {
                return false;
            }
            position += 5;
            offset_seconds = sign * (offset_hour * 3600 + offset_minute * 60);
        } else {
            return false;
        }
    }

    if (position != value.size()) {
        return false;
    }
    if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 ||
        minute > 59 || second > 60) {
        return false;
    }

    std::tm tm{};
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_sec = second;
    tm.tm_isdst = 0;

    const std::time_t utc = timegmPortable(&tm);
    if (utc == static_cast<std::time_t>(-1)) {
        return false;
    }
    out = utc - offset_seconds;
    return true;
}

bool Ship24Client::parseTrackerCreation(const std::string& body,
                                        Ship24FetchResult& out) {
    out = Ship24FetchResult{};
    json root = json::parse(body, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return false;
    }

    const auto data_it = root.find("data");
    if (data_it == root.end() || !data_it->is_object()) {
        return false;
    }

    const json* tracker = nullptr;
    const auto tracker_it = data_it->find("tracker");
    if (tracker_it != data_it->end() && tracker_it->is_object()) {
        tracker = &*tracker_it;
    }

    std::string tracker_id;
    if (tracker != nullptr) {
        tracker_id = readString(*tracker, "trackerId");
    }
    if (tracker_id.empty()) {
        tracker_id = readString(*data_it, "trackerId");
    }
    if (tracker_id.empty()) {
        return false;
    }

    out.tracker_id = tracker_id;
    out.tracker_created = true;
    out.has_results = false;
    out.ok = true;
    out.tracking.tracker_id = tracker_id;
    if (tracker != nullptr) {
        out.tracking.tracking_number = readString(*tracker, "trackingNumber");
        out.tracking.courier_code = readCourierCode(*tracker);
    }
    return true;
}

bool Ship24Client::parseResults(const std::string& body,
                                Ship24FetchResult& out) {
    out = Ship24FetchResult{};
    json root = json::parse(body, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return false;
    }

    const auto data_it = root.find("data");
    if (data_it == root.end() || !data_it->is_object()) {
        return false;
    }

    const auto trackings_it = data_it->find("trackings");
    if (trackings_it == data_it->end()) {
        // Некоторые ответы без результатов вообще не содержат массив.
        out.has_results = false;
        out.ok = true;
        return true;
    }
    if (!trackings_it->is_array()) {
        return false;
    }

    if (trackings_it->empty()) {
        out.has_results = false;
        out.ok = true;
        return true;
    }

    const json& first = (*trackings_it)[0];
    if (!first.is_object()) {
        return false;
    }

    Ship24Tracking tracking;

    const auto tracker_it = first.find("tracker");
    if (tracker_it != first.end() && tracker_it->is_object()) {
        tracking.tracker_id = readString(*tracker_it, "trackerId");
        tracking.tracking_number = readString(*tracker_it, "trackingNumber");
        tracking.courier_code = readCourierCode(*tracker_it);
    }

    const auto shipment_it = first.find("shipment");
    if (shipment_it != first.end() && shipment_it->is_object()) {
        tracking.status_milestone =
            readString(*shipment_it, "statusMilestone");
        tracking.status_code = readString(*shipment_it, "statusCode");
        tracking.status_category =
            readString(*shipment_it, "statusCategory");
    }

    const auto events_it = first.find("events");
    if (events_it != first.end() && events_it->is_array()) {
        int fallback_order = 0;
        for (const auto& item : *events_it) {
            if (!item.is_object()) {
                continue;
            }
            Ship24Event event;
            event.event_id = readString(item, "eventId");
            event.occurrence_datetime =
                readString(item, "occurrenceDatetime");
            parseOccurrenceDatetime(event.occurrence_datetime,
                                    event.occurred_at);
            event.order = readInt(item, "order", fallback_order);
            event.location = readString(item, "location");
            event.description = readString(item, "status");
            event.status_code = readString(item, "statusCode");
            event.status_category = readString(item, "statusCategory");
            event.status_milestone = readString(item, "statusMilestone");
            tracking.events.push_back(std::move(event));
            ++fallback_order;
        }
    }

    if (tracking.status_milestone.empty() && !tracking.events.empty()) {
        tracking.status_milestone = tracking.events.front().status_milestone;
    }
    if (tracking.status_code.empty() && !tracking.events.empty()) {
        tracking.status_code = tracking.events.front().status_code;
    }
    if (tracking.status_category.empty() && !tracking.events.empty()) {
        tracking.status_category = tracking.events.front().status_category;
    }

    out.tracking = std::move(tracking);
    out.has_results = true;
    out.ok = true;
    return true;
}

Ship24Error Ship24Client::parseApiError(int http_status,
                                        const std::string& body,
                                        int retry_after_seconds) {
    Ship24Error error;
    error.http_status = http_status;
    error.retry_after_seconds = retry_after_seconds;

    std::string code;
    std::string message;
    json root = json::parse(body, nullptr, false);
    if (!root.is_discarded() && root.is_object()) {
        const auto errors_it = root.find("errors");
        if (errors_it != root.end() && errors_it->is_array() &&
            !errors_it->empty() && (*errors_it)[0].is_object()) {
            code = readString((*errors_it)[0], "code");
            message = readString((*errors_it)[0], "message");
        }
    }
    (void)message;  // Сырой текст не показываем пользователю.
    error.code = code;

    if (code == "quota_limit_reached") {
        error.kind = Ship24ErrorKind::QuotaExceeded;
    } else if (code == "no_active_subscription") {
        error.kind = Ship24ErrorKind::PermissionDenied;
    } else if (code == "validation_error") {
        error.kind = Ship24ErrorKind::InvalidTrackingNumber;
    } else if (code == "tracker_not_found" || code == "parcel_not_found") {
        error.kind = Ship24ErrorKind::NotFound;
    } else if (code == "request_conflict" || code == "tracker_conflict") {
        error.kind = Ship24ErrorKind::Conflict;
    } else if (code == "processing_error") {
        error.kind = Ship24ErrorKind::ServiceUnavailable;
    } else if (http_status == 400 || http_status == 422) {
        error.kind = Ship24ErrorKind::InvalidTrackingNumber;
    } else if (http_status == 401) {
        error.kind = Ship24ErrorKind::Unauthorized;
    } else if (http_status == 402) {
        error.kind = Ship24ErrorKind::QuotaExceeded;
    } else if (http_status == 403) {
        error.kind = Ship24ErrorKind::PermissionDenied;
    } else if (http_status == 404) {
        error.kind = Ship24ErrorKind::NotFound;
    } else if (http_status == 409) {
        error.kind = Ship24ErrorKind::Conflict;
    } else if (http_status == 429) {
        error.kind = Ship24ErrorKind::RateLimited;
    } else if (http_status >= 500) {
        error.kind = Ship24ErrorKind::ServiceUnavailable;
    } else {
        error.kind = Ship24ErrorKind::InvalidResponse;
    }

    error.message = Ship24Service::userMessage(error);
    return error;
}

Ship24Error Ship24Client::networkError(const std::string& operation,
                                       int error_code) const {
    (void)operation;
    Ship24Error error;
    switch (static_cast<httplib::Error>(error_code)) {
    case httplib::Error::ConnectionTimeout:
    case httplib::Error::Read:
        error.kind = Ship24ErrorKind::Timeout;
        break;
    default:
        error.kind = Ship24ErrorKind::Network;
        break;
    }
    error.message = Ship24Service::userMessage(error);
    return error;
}

Ship24FetchResult Ship24Client::createTracker(
    const std::string& tracking_number) {
    Ship24FetchResult result;
    if (api_key_.empty()) {
        result.error.kind = Ship24ErrorKind::MissingApiKey;
        result.error.message = Ship24Service::userMessage(result.error);
        return result;
    }
    if (!baseUrlAllowed(base_url_)) {
        result.error.kind = Ship24ErrorKind::Network;
        result.error.message =
            "Ship24 должен использовать HTTPS (кроме локальных тестов).";
        return result;
    }

    const json payload = {{"trackingNumber", tracking_number}};
    const HttpResponse response = performRequest(
        api_key_, base_url_, timeout_seconds_, "POST", "/public/v1/trackers",
        payload.dump());

    if (!response.transport_ok) {
        result.error = networkError("create", static_cast<int>(response.transport_error));
        return result;
    }
    if (response.status < 200 || response.status >= 300) {
        result.error = parseApiError(response.status, response.body,
                                     response.retry_after_seconds);
        return result;
    }
    if (!parseTrackerCreation(response.body, result)) {
        result.ok = false;
        result.error.kind = Ship24ErrorKind::InvalidResponse;
        result.error.http_status = response.status;
        result.error.message = Ship24Service::userMessage(result.error);
        return result;
    }

    result.tracking.tracking_number = tracking_number;
    result.tracking.tracker_id = result.tracker_id;
    return result;
}

Ship24FetchResult Ship24Client::getResults(const std::string& tracker_id) {
    Ship24FetchResult result;
    if (api_key_.empty()) {
        result.error.kind = Ship24ErrorKind::MissingApiKey;
        result.error.message = Ship24Service::userMessage(result.error);
        return result;
    }
    if (!baseUrlAllowed(base_url_)) {
        result.error.kind = Ship24ErrorKind::Network;
        result.error.message =
            "Ship24 должен использовать HTTPS (кроме локальных тестов).";
        return result;
    }

    const std::string path =
        "/public/v1/trackers/" + encodePathSegment(tracker_id) + "/results";
    const HttpResponse response = performRequest(
        api_key_, base_url_, timeout_seconds_, "GET", path, std::string());

    if (!response.transport_ok) {
        result.error = networkError("results", static_cast<int>(response.transport_error));
        return result;
    }
    if (response.status < 200 || response.status >= 300) {
        result.error = parseApiError(response.status, response.body,
                                     response.retry_after_seconds);
        return result;
    }
    if (!parseResults(response.body, result)) {
        result.ok = false;
        result.error.kind = Ship24ErrorKind::InvalidResponse;
        result.error.http_status = response.status;
        result.error.message = Ship24Service::userMessage(result.error);
        return result;
    }

    if (result.tracker_id.empty()) {
        result.tracker_id = tracker_id;
    }
    if (result.tracking.tracker_id.empty()) {
        result.tracking.tracker_id = tracker_id;
    }
    if (!result.has_results) {
        result.warning.kind = Ship24ErrorKind::NotReady;
        result.warning.message = Ship24Service::userMessage(result.warning);
    }
    return result;
}

Ship24FetchResult Ship24Client::fetchOnce(const std::string& tracking_number,
                                          const std::string& tracker_id) {
    if (!tracker_id.empty()) {
        Ship24FetchResult results = getResults(tracker_id);
        if (results.ok) {
            return results;
        }
        // Сохранённый трекер мог быть удалён/архивирован. В этом случае
        // создаём новый, но только при явном tracker_not_found.
        const bool recreate = results.error.kind == Ship24ErrorKind::NotFound &&
                              results.error.code == "tracker_not_found";
        if (!recreate) {
            return results;
        }
    }

    Ship24FetchResult created = createTracker(tracking_number);
    if (!created.ok) {
        return created;
    }

    Ship24FetchResult results = getResults(created.tracker_id);
    if (results.ok) {
        results.tracker_created = true;
        return results;
    }

    // Трекер уже создан, поэтому его ID нужно сохранить даже если результаты
    // ещё не готовы или временно недоступны.
    created.has_results = false;
    created.warning = results.error;
    created.tracking.tracking_number = tracking_number;
    created.tracking.tracker_id = created.tracker_id;
    return created;
}

Ship24FetchResult Ship24Client::fetchTracking(
    const std::string& tracking_number, const std::string& tracker_id) {
    if (api_key_.empty()) {
        Ship24FetchResult result;
        result.error.kind = Ship24ErrorKind::MissingApiKey;
        result.error.message = Ship24Service::userMessage(result.error);
        return result;
    }
    return fetchOnce(tracking_number, tracker_id);
}
