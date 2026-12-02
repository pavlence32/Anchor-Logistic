#pragma once

#include <ctime>
#include <optional>
#include <string>
#include <vector>

#include "Ship24Types.h"

// Ошибки намеренно описаны категориями: пользователю показывается понятное
// сообщение, а сырые HTTP/JSON-диагностики и секреты не выводятся.
enum class Ship24ErrorKind
{
    None,
    MissingApiKey,
    InvalidTrackingNumber,
    Unauthorized,
    PermissionDenied,
    RateLimited,
    QuotaExceeded,
    NotFound,
    NotReady,
    Conflict,
    Network,
    Timeout,
    ServiceUnavailable,
    InvalidResponse,
    Storage
};

struct Ship24Error
{
    Ship24ErrorKind kind = Ship24ErrorKind::None;
    std::string message;
    std::string code;
    int http_status = 0;
    int retry_after_seconds = 0;

    bool ok() const { return kind == Ship24ErrorKind::None; }
};

struct Ship24FetchResult
{
    bool ok = false;
    bool has_results = false;
    bool tracker_created = false;
    std::string tracker_id;
    Ship24Tracking tracking;
    Ship24Error error;
    // Нефатальное предупреждение: например, трекер создан, но результаты
    // ещё не готовы. В этом случае tracker_id всё равно нужно сохранить.
    Ship24Error warning;
};

// Интерфейс вынесен отдельно, чтобы UI и тесты могли подменять Ship24
// детерминированной заглушкой и не расходовать живую квоту.
class IShip24Client
{
public:
    virtual ~IShip24Client() = default;
    virtual Ship24FetchResult fetchTracking(const std::string& tracking_number,
                                            const std::string& tracker_id) = 0;
    virtual bool configured() const { return true; }
};

// Хранилище отделено от IRepository: данные Ship24 не должны смешиваться
// с учебной симуляцией заказов и складом.
class IShip24Store
{
public:
    virtual ~IShip24Store() = default;
    virtual std::optional<Ship24StoredTracking> findTracking(
        int client_id, const std::string& tracking_number) = 0;
    virtual std::vector<Ship24StoredTracking> listTrackings(int client_id) = 0;
    // Атомарно сохраняет запись и историю событий без дублей.
    virtual bool saveTracking(const Ship24StoredTracking& record) = 0;
};

struct Ship24UpdateResult
{
    bool ok = false;
    bool has_results = false;
    bool tracker_created = false;
    Ship24Tracking tracking;
    Ship24Error error;
    Ship24Error warning;
};

// Сервис связывает API-клиент и хранилище: загружает сохранённый trackerId,
// повторно использует его, атомарно сохраняет результаты и не стирает
// прежнюю историю при сетевой ошибке.
class Ship24Service
{
public:
    Ship24Service(IShip24Client& client, IShip24Store& store);

    Ship24UpdateResult update(int client_id, const std::string& tracking_number);

    std::optional<Ship24StoredTracking> find(int client_id,
                                             const std::string& tracking_number);
    std::vector<Ship24StoredTracking> list(int client_id);

    bool configured() const { return client_.configured(); }

    // Приводит номер к виду, который ожидает Ship24: верхний регистр,
    // без пробелов. Бросает std::invalid_argument при некорректном номере.
    static std::string normalizeTrackingNumber(const std::string& value);

    // Понятное пользователю сообщение без технических деталей.
    static std::string userMessage(const Ship24Error& error);

private:
    IShip24Client& client_;
    IShip24Store& store_;
};
