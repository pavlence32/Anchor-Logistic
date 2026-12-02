#pragma once

#include <ctime>
#include <string>

#include "Ship24Service.h"

// HTTP-клиент Ship24 Tracking API.
// Запросы идут только по HTTPS с проверкой сертификата; ключ читается из
// окружения и никогда не попадает в URL, логи или базу данных.
class Ship24Client final : public IShip24Client
{
public:
    static constexpr const char* default_base_url = "https://api.ship24.com";
    static constexpr const char* api_key_env = "SHIP24_API_KEY";

    explicit Ship24Client(std::string api_key,
                          std::string base_url = default_base_url,
                          int timeout_seconds = 15);

    Ship24FetchResult fetchTracking(const std::string& tracking_number,
                                    const std::string& tracker_id) override;
    bool configured() const override { return !api_key_.empty(); }

    // Ключ читается из SHIP24_API_KEY. Пустая строка означает, что ключ не
    // задан; сам ключ не логируется и не возвращается в сообщениях об ошибке.
    static std::string apiKeyFromEnvironment();

    static bool parseTrackerCreation(const std::string& body,
                                     Ship24FetchResult& out);
    static bool parseResults(const std::string& body, Ship24FetchResult& out);
    static Ship24Error parseApiError(int http_status, const std::string& body,
                                     int retry_after_seconds = 0);
    // Разбирает ISO-8601 из Ship24. Если время не указано или формат
    // неожиданный, возвращает false (сырая строка сохраняется).
    static bool parseOccurrenceDatetime(const std::string& text,
                                        std::time_t& out);

private:
    Ship24FetchResult createTracker(const std::string& tracking_number);
    Ship24FetchResult getResults(const std::string& tracker_id);
    Ship24FetchResult fetchOnce(const std::string& tracking_number,
                                const std::string& tracker_id);
    Ship24Error networkError(const std::string& operation,
                             int error_code) const;

    std::string api_key_;
    std::string base_url_;
    int timeout_seconds_;
};
