#include "Ship24Service.h"

#include <cctype>
#include <stdexcept>
#include <utility>

namespace {

bool isAllowedTrackingChar(unsigned char ch) {
    return std::isalnum(ch) != 0 || ch == '-' || ch == '_' || ch == '/' ||
           ch == '.';
}

}  // namespace

Ship24Service::Ship24Service(IShip24Client& client, IShip24Store& store)
    : client_(client), store_(store) {}

std::string Ship24Service::normalizeTrackingNumber(const std::string& value) {
    std::string normalized;
    normalized.reserve(value.size());
    bool has_alphanumeric = false;

    for (unsigned char ch : value) {
        if (std::isspace(ch) != 0) {
            continue;
        }
        if (!isAllowedTrackingChar(ch)) {
            throw std::invalid_argument(
                "Трек-номер может содержать только буквы, цифры, -, _, / и .");
        }
        if (std::isalnum(ch) != 0) {
            has_alphanumeric = true;
        }
        normalized.push_back(static_cast<char>(std::toupper(ch)));
    }

    if (normalized.size() < 5 || normalized.size() > 50 || !has_alphanumeric) {
        throw std::invalid_argument(
            "Трек-номер должен содержать 5–50 символов: буквы, цифры, -, _, /, .");
    }
    return normalized;
}

Ship24UpdateResult Ship24Service::update(int client_id,
                                         const std::string& tracking_number) {
    Ship24UpdateResult result;

    if (client_id <= 0) {
        result.error.kind = Ship24ErrorKind::Storage;
        result.error.message = "Аккаунт не выбран.";
        return result;
    }

    std::string normalized;
    try {
        normalized = normalizeTrackingNumber(tracking_number);
    } catch (const std::invalid_argument& error) {
        result.error.kind = Ship24ErrorKind::InvalidTrackingNumber;
        result.error.message = error.what();
        return result;
    }

    std::optional<Ship24StoredTracking> existing;
    try {
        existing = store_.findTracking(client_id, normalized);
    } catch (const std::exception&) {
        result.error.kind = Ship24ErrorKind::Storage;
        result.error.message = "Не удалось прочитать сохранённые данные.";
        return result;
    }

    const std::string tracker_id =
        existing ? existing->tracking.tracker_id : std::string();

    Ship24FetchResult fetched;
    try {
        fetched = client_.fetchTracking(normalized, tracker_id);
    } catch (const std::exception&) {
        result.error.kind = Ship24ErrorKind::Network;
        result.error.message = "Не удалось выполнить запрос к Ship24.";
        return result;
    }

    if (!fetched.ok) {
        result.error = fetched.error;
        // История и статус не перезаписываются: в хранилище ничего не пишем.
        return result;
    }

    Ship24StoredTracking record;
    record.client_id = client_id;
    if (existing) {
        record.id = existing->id;
        record.tracking = existing->tracking;
    }
    record.tracking.tracking_number = normalized;

    if (!fetched.tracker_id.empty()) {
        record.tracking.tracker_id = fetched.tracker_id;
    }

    if (fetched.has_results) {
        Ship24Tracking fresh = fetched.tracking;
        fresh.tracking_number = normalized;
        if (fresh.tracker_id.empty()) {
            fresh.tracker_id = record.tracking.tracker_id;
        }
        if (fresh.courier_code.empty()) {
            fresh.courier_code = record.tracking.courier_code;
        }
        record.tracking = std::move(fresh);
    }

    // Время обновления отражает последний успешно полученный набор данных.
    // Создание трекера без результатов не должно выглядеть как свежая история.
    if (fetched.has_results) {
        record.tracking.updated_at = std::time(nullptr);
    }

    bool saved = false;
    try {
        saved = store_.saveTracking(record);
    } catch (const std::exception&) {
        saved = false;
    }
    if (!saved) {
        result.error.kind = Ship24ErrorKind::Storage;
        result.error.message = "Не удалось сохранить данные отслеживания.";
        return result;
    }

    result.ok = true;
    result.has_results = fetched.has_results;
    result.tracker_created = fetched.tracker_created;
    result.tracking = record.tracking;
    result.warning = fetched.warning;
    return result;
}

std::optional<Ship24StoredTracking> Ship24Service::find(
    int client_id, const std::string& tracking_number) {
    if (client_id <= 0) {
        return std::nullopt;
    }
    try {
        return store_.findTracking(client_id,
                                   normalizeTrackingNumber(tracking_number));
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::vector<Ship24StoredTracking> Ship24Service::list(int client_id) {
    if (client_id <= 0) {
        return {};
    }
    try {
        return store_.listTrackings(client_id);
    } catch (const std::exception&) {
        return {};
    }
}

std::string Ship24Service::userMessage(const Ship24Error& error) {
    switch (error.kind) {
    case Ship24ErrorKind::None:
        return {};
    case Ship24ErrorKind::MissingApiKey:
        return "Ship24 не настроен: задайте переменную окружения "
               "SHIP24_API_KEY и перезапустите приложение.";
    case Ship24ErrorKind::InvalidTrackingNumber:
        return "Введите корректный трек-номер: 5–50 символов (буквы, цифры, "
               "-, _, /, .).";
    case Ship24ErrorKind::Unauthorized:
        return "Ship24 отклонил API-ключ. Проверьте SHIP24_API_KEY.";
    case Ship24ErrorKind::PermissionDenied:
        return "У ключа Ship24 нет доступа к отслеживанию. Проверьте подписку "
               "и права ключа.";
    case Ship24ErrorKind::RateLimited: {
        std::string message =
            "Слишком много запросов к Ship24. Подождите и повторите вручную.";
        if (error.retry_after_seconds > 0) {
            message += " Повтор через " +
                       std::to_string(error.retry_after_seconds) + " сек.";
        }
        return message;
    }
    case Ship24ErrorKind::QuotaExceeded:
        return "Месячная квота Ship24 исчерпана. Отслеживание станет доступно "
               "после обновления тарифа.";
    case Ship24ErrorKind::NotFound:
        return "Ship24 пока не нашёл этот трек-номер. Проверьте номер или "
               "повторите позже.";
    case Ship24ErrorKind::NotReady:
        return "Ship24 ещё не получил события по этому трек-номеру. "
               "Повторите обновление позже.";
    case Ship24ErrorKind::Conflict:
        return "Ship24 уже обрабатывает этот трек-номер. Повторите обновление "
               "позже.";
    case Ship24ErrorKind::Network:
        return "Не удалось связаться с Ship24. Проверьте интернет и повторите "
               "позже.";
    case Ship24ErrorKind::Timeout:
        return "Ship24 не ответил вовремя. Повторите обновление позже.";
    case Ship24ErrorKind::ServiceUnavailable:
        return "Сервис Ship24 временно недоступен. Повторите позже.";
    case Ship24ErrorKind::InvalidResponse:
        return "Ship24 вернул неожиданный ответ. Сохранённые данные не "
               "изменены.";
    case Ship24ErrorKind::Storage:
        return error.message.empty()
                   ? "Не удалось сохранить данные отслеживания. Попробуйте ещё раз."
                   : error.message;
    }
    return "Неизвестная ошибка Ship24.";
}
