#pragma once

#include <mutex>
#include <string>

#include "interface.h"

// Отслеживание реальных почтовых отправлений через 17TRACK API v2.2.
// API-ключ по умолчанию берётся из переменной окружения TRACK17_API_KEY.
class TrackingService final : public ITrackingProvider
{
public:
    static constexpr const char* default_base_url = "https://api.17track.net";
    static constexpr const char* default_user_agent =
        "Anchor-Logistic/1.0 (educational project)";
    static constexpr const char* api_key_env_var = "TRACK17_API_KEY";

    explicit TrackingService(
        std::string api_key = envApiKey(),
        std::string base_url = default_base_url,
        int timeout_seconds = 10,
        std::string user_agent = default_user_agent);

    bool isConfigured() const override;
    bool registerTracking(const std::string& tracking_number) override;
    bool getTrackingInfo(const std::string& tracking_number, TrackingInfo& out) override;
    std::string lastError() const override;

    static std::string envApiKey();
    static std::string statusLabel(const std::string& status);
    static bool parseRegisterResponse(const std::string& body, std::string& error_out);
    static bool parseTrackInfoResponse(const std::string& body,
                                       TrackingInfo& out,
                                       std::string& error_out);

private:
    bool postJson(const std::string& path,
                  const std::string& request_body,
                  std::string& response_body);
    void setError(std::string message);

    std::string api_key_;
    std::string base_url_;
    int timeout_seconds_;
    std::string user_agent_;
    mutable std::mutex mutex_;
    std::string last_error_;
};
