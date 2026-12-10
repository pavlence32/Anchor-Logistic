#include "LogisticService.h"
#include "phone.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <set>
#include <utility>

LogisticService::LogisticService(IRepository &repository, IGeocoder &geocoder,
                                 IRouteProvider &route_provider,
                                 Coordinates warehouse)
    : repository_(repository), geocoder_(geocoder),
      route_provider_(route_provider), warehouse_(warehouse) {}

Transport LogisticService::selectTransport(double weight_kg) const
{
    if (!(weight_kg > 0.0))
        throw std::invalid_argument("Вес груза должен быть больше нуля");
    if (weight_kg <= car_capacity_kg)
        return Transport::Car;
    if (weight_kg <= truck_capacity_kg)
        return Transport::Truck;
    throw std::invalid_argument("Вес груза превышает грузоподъемность транспорта");
}

double LogisticService::estimateDistanceKm(Coordinates destination) const {
    constexpr double earth_radius_km = 6371.0;
    constexpr double radians = 3.14159265358979323846 / 180.0;
    const double from_lat = warehouse_.latitude * radians;
    const double to_lat = destination.latitude * radians;
    const double delta_lat = (destination.latitude - warehouse_.latitude) * radians;
    const double delta_lon = (destination.longitude - warehouse_.longitude) * radians;
    const double a = std::sin(delta_lat / 2.0) * std::sin(delta_lat / 2.0) +
        std::cos(from_lat) * std::cos(to_lat) *
        std::sin(delta_lon / 2.0) * std::sin(delta_lon / 2.0);
    const double straight_line_km = earth_radius_km * 2.0 *
        std::atan2(std::sqrt(a), std::sqrt(std::max(0.0, 1.0 - a)));
    return straight_line_km * 1.25; // приблизительная поправка на дорожный маршрут
}

double LogisticService::deliveryPriceUsd(double weight_kg, double distance_km,
                                         DeliveryTariff tariff) {
    double base = 0.0;
    double per_km = 0.0;
    double per_kg = 0.0;
    switch (tariff) {
        case DeliveryTariff::Economy: base = 4.0; per_km = 0.10; per_kg = 0.12; break;
        case DeliveryTariff::Standard: base = 6.0; per_km = 0.16; per_kg = 0.20; break;
        case DeliveryTariff::Express: base = 10.0; per_km = 0.25; per_kg = 0.30; break;
    }
    return std::round((base + std::max(0.0, distance_km) * per_km +
                       std::max(0.0, weight_kg) * per_kg) * 100.0) / 100.0;
}

DeliveryQuote LogisticService::quoteDelivery(double weight_kg, Coordinates destination,
                                               DeliveryTariff tariff) const {
    DeliveryQuote quote;
    quote.tariff = tariff;
    try {
        const Transport automatic = selectTransport(weight_kg);
        if (tariff == DeliveryTariff::Economy) {
            quote.transport = Transport::Truck;
        } else if (tariff == DeliveryTariff::Express) {
            if (weight_kg > car_capacity_kg)
                throw std::invalid_argument("Экспресс доступен для посылок до 20 кг");
            quote.transport = Transport::Car;
        } else {
            quote.transport = automatic;
        }
    } catch (const std::invalid_argument& error) {
        quote.unavailable_reason = error.what();
        return quote;
    }
    if (weight_kg > truck_capacity_kg) {
        quote.unavailable_reason = "Вес превышает ограничение 1000 кг";
        return quote;
    }
    const auto couriers = repository_.getCouriers();
    const bool courier_available = std::any_of(couriers.begin(), couriers.end(),
        [&](const Courier& courier) {
            return courier.Is_available() && courier.Get_transport() == quote.transport;
        });
    if (!courier_available) {
        quote.unavailable_reason = "Нет свободного курьера для этого тарифа";
        return quote;
    }
    const double distance_km = estimateDistanceKm(destination);
    quote.price_usd = deliveryPriceUsd(weight_kg, distance_km, tariff);
    const bool truck = quote.transport == Transport::Truck;
    const double speed_kmh = truck ? 50.0 : 60.0;
    double travel_factor = 1.0;
    int handling_hours = 12;
    if (tariff == DeliveryTariff::Economy) {
        travel_factor = 1.5;
        handling_hours = 24;
    } else if (tariff == DeliveryTariff::Express) {
        travel_factor = 0.65;
        handling_hours = 3;
    }
    const double hours = distance_km / speed_kmh * travel_factor +
        static_cast<double>(weightDelay(weight_kg).count()) + handling_hours;
    quote.eta_hours = std::max(1, static_cast<int>(std::ceil(hours)));
    quote.available = true;
    return quote;
}

bool LogisticService::findClient(int client_id, Client &client) const
{
    if (client_id <= 0)
        return false;
    return repository_.findClient(client_id, client);
}

bool LogisticService::findClientByPhone(const std::string& phone, Client& client) const {
    return repository_.findClientByPhone(normalizePhone(phone), client);
}

int LogisticService::registerClient(const std::string &name,
                                    const std::string &phone,
                                    const std::string &address, const Coordinates *known_coordinates)
{
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string normalized_phone = normalizePhone(phone);
    Client existing;
    if (repository_.findClientByPhone(normalized_phone, existing))
        throw ClientAlreadyRegistered(existing.Get_id());

    if (name.empty() || phone.empty() || address.empty())
        throw std::invalid_argument("Данные клиента не должны быть пустыми");

    Coordinates coordinates;
    if (known_coordinates)
        coordinates = *known_coordinates;
    else if (!geocoder_.geocode(address, coordinates))
        throw std::runtime_error("Не удалось определить координаты адреса");
    return repository_.addClient(name, phone, address, coordinates);
}

int LogisticService::registerAccount(const std::string& name, const std::string& phone,
    const std::string& address, const std::string& login, const std::string& password,
    const Coordinates* known_coordinates) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto normalized_login = auth::normalizeLogin(login);
    auth::validatePassword(password);
    const auto normalized_phone = normalizePhone(phone);
    if (name.empty() || address.empty())
        throw std::invalid_argument("Данные клиента не должны быть пустыми");
    Client existing;
    if (repository_.findClientByPhone(normalized_phone, existing))
        throw std::invalid_argument("Этот телефон уже зарегистрирован. Войдите в существующий аккаунт");
    ClientCredentials credentials;
    if (repository_.findCredentials(normalized_login, credentials))
        throw std::invalid_argument("Этот логин уже занят");
    Coordinates coordinates;
    if (known_coordinates) coordinates = *known_coordinates;
    else if (!geocoder_.geocode(address, coordinates))
        throw std::runtime_error("Не удалось определить координаты адреса");
    credentials = {0, normalized_login, auth::hashPassword(password)};
    return repository_.addClientWithCredentials(
        Client(0, name, normalized_phone, address, coordinates), credentials);
}

bool LogisticService::authenticate(const std::string& login, const std::string& password,
                                    Client& client) const {
    client = Client{};
    std::string normalized;
    try { normalized = auth::normalizeLogin(login); }
    catch (const std::invalid_argument&) { return false; }
    ClientCredentials credentials;
    const bool found = repository_.findCredentials(normalized, credentials);
    const bool matches = auth::verifyPassword(password, credentials.password_hash);
    return found && matches && repository_.findClient(credentials.client_id, client);
}

Courier LogisticService::reserveCourier(Transport transport)
{
    const std::vector<Courier> couriers = repository_.getCouriers();
    for (const Courier &courier : couriers)
    {
        if (courier.Is_available() && courier.Get_transport() == transport)
        {
            repository_.setCourierAvailable(courier.Get_id(), false);
            return courier;
        }
    }
    throw std::runtime_error("Свободный подходящий курьер отсутствует");
}

bool LogisticService::createOrder(int client_id, double weight_kg,
                                  Order &created_order, const std::string &destination,
                                  const Coordinates *known_coordinates)
{
    return createOrderInternal(client_id, weight_kg, created_order, destination, known_coordinates, nullptr);
}

std::chrono::hours LogisticService::weightDelay(double weight_kg) {
    return std::chrono::hours(weight_kg > 10.0 ? static_cast<int>(std::ceil(weight_kg)) : 0);
}

void LogisticService::setTrackingProvider(ITrackingProvider* provider) {
    std::lock_guard<std::mutex> lock(mutex_);
    tracking_provider_ = provider;
}

bool LogisticService::hasRealTracking() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return tracking_provider_ != nullptr && tracking_provider_->isConfigured();
}

bool LogisticService::isSimulatedTrackingNumber(const std::string& normalized) {
    return normalized.size() == 13 &&
           normalized.compare(0, 2, "AL") == 0 &&
           normalized.compare(11, 2, "BY") == 0 &&
           std::all_of(normalized.begin() + 2, normalized.begin() + 11,
                       [](unsigned char c) { return c >= '0' && c <= '9'; });
}

bool LogisticService::isValidRealTrackingNumber(const std::string& normalized) {
    if (normalized.size() < 8 || normalized.size() > 40) return false;
    if (isSimulatedTrackingNumber(normalized)) return false;
    if (normalized.size() >= 4 &&
        normalized.compare(0, 2, "AL") == 0 &&
        normalized.compare(normalized.size() - 2, 2, "BY") == 0) {
        return false;
    }
    bool has_digit = false;
    for (unsigned char c : normalized) {
        const bool is_upper = (c >= 'A' && c <= 'Z');
        const bool is_digit = (c >= '0' && c <= '9');
        if (!is_upper && !is_digit) return false;
        if (is_digit) has_digit = true;
    }
    return has_digit;
}

void LogisticService::refreshWarehouseItemUnlocked(WarehouseItem& item) {
    if (!tracking_provider_ || !tracking_provider_->isConfigured()) {
        throw std::runtime_error("API-ключ 17TRACK не задан (переменная окружения TRACK17_API_KEY)");
    }
    TrackingInfo info;
    if (!tracking_provider_->getTrackingInfo(item.tracking_number, info)) {
        const std::string err = tracking_provider_->lastError();
        throw std::runtime_error(err.empty() ? "Не удалось получить статус из 17TRACK" : err);
    }
    const auto now = std::time(nullptr);
    if (!info.carrier.empty()) item.carrier = info.carrier;
    if (!info.status.empty()) item.tracking_status = info.status;
    if (!info.last_event.empty()) item.last_event = info.last_event;
    if (info.weight_kg >= 1 && info.weight_kg <= 50 && item.order_id == 0) {
        item.weight_kg = info.weight_kg;
    }
    if (info.delivered && item.arrives_at > now) {
        item.arrives_at = now;
    }
    item.last_synced_at = now;
    if (!repository_.updateWarehouseItemTracking(item)) {
        throw std::runtime_error("Не удалось сохранить обновлённый статус трека");
    }
}

WarehouseItem LogisticService::registerWarehouseItem(int client_id, const std::string& tracking_number) {
    std::lock_guard<std::mutex> lock(mutex_);
    Client client;
    if (!findClient(client_id, client)) throw std::invalid_argument("Клиент не найден");
    const auto first = tracking_number.find_first_not_of(" \t\r\n");
    const auto last = tracking_number.find_last_not_of(" \t\r\n");
    std::string normalized = first == std::string::npos ? std::string() :
        tracking_number.substr(first, last - first + 1);
    for (char& c : normalized) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }

    static thread_local std::mt19937 random(std::random_device{}());

    if (isSimulatedTrackingNumber(normalized)) {
        WarehouseItem item;
        item.client_id = client_id;
        item.tracking_number = normalized;
        item.weight_kg = std::uniform_int_distribution<int>(2, 50)(random);
        item.registered_at = std::time(nullptr);
        item.arrives_at = item.registered_at + warehouse_route_hours * 3600 / warehouse_time_scale;
        item.is_real_tracking = false;
        item.id = repository_.addWarehouseItem(item);
        return item;
    }

    if (!tracking_provider_ || !tracking_provider_->isConfigured()) {
        throw std::invalid_argument(
            "Введите трек вида AL123456789BY: AL, ровно 9 цифр и BY "
            "(для реальных треков задайте TRACK17_API_KEY)");
    }

    if (!isValidRealTrackingNumber(normalized)) {
        throw std::invalid_argument(
            "Некорректный трек-номер: введите 8–40 латинских букв и цифр "
            "или учебный трек вида AL123456789BY");
    }

    if (repository_.hasWarehouseTrackingNumber(normalized)) {
        throw std::invalid_argument("Этот трек-номер уже добавлен");
    }

    if (!tracking_provider_->registerTracking(normalized)) {
        const std::string err = tracking_provider_->lastError();
        throw std::runtime_error(err.empty() ? "Не удалось зарегистрировать трек в 17TRACK" : err);
    }

    const auto now = std::time(nullptr);
    WarehouseItem item;
    item.client_id = client_id;
    item.tracking_number = normalized;
    item.weight_kg = std::uniform_int_distribution<int>(2, 50)(random);
    item.registered_at = now;
    item.arrives_at = WarehouseItem::pending_arrival_time;
    item.is_real_tracking = true;
    item.tracking_status = "NotFound";
    item.last_event = "Трек зарегистрирован в 17TRACK, ожидаем данные от перевозчика";
    item.last_synced_at = now;

    TrackingInfo info;
    if (tracking_provider_->getTrackingInfo(normalized, info)) {
        if (!info.carrier.empty()) item.carrier = info.carrier;
        if (!info.status.empty()) item.tracking_status = info.status;
        if (!info.last_event.empty()) item.last_event = info.last_event;
        if (info.weight_kg >= 1 && info.weight_kg <= 50) item.weight_kg = info.weight_kg;
        if (info.delivered) item.arrives_at = now;
    }

    item.id = repository_.addWarehouseItem(item);
    return item;
}

WarehouseItem LogisticService::refreshWarehouseItem(int client_id, int item_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    Client client;
    if (!findClient(client_id, client)) throw std::invalid_argument("Клиент не найден");
    auto items = repository_.getWarehouseItems(client_id);
    for (auto& item : items) {
        if (item.id == item_id) {
            if (!item.is_real_tracking) {
                throw std::invalid_argument("Учебный трек обновляется автоматически по таймеру");
            }
            refreshWarehouseItemUnlocked(item);
            return item;
        }
    }
    throw std::invalid_argument("Товар на складе не найден");
}

int LogisticService::refreshAllWarehouseItems(int client_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    Client client;
    if (!findClient(client_id, client)) throw std::invalid_argument("Клиент не найден");
    if (!tracking_provider_ || !tracking_provider_->isConfigured()) {
        throw std::runtime_error("API-ключ 17TRACK не задан (переменная окружения TRACK17_API_KEY)");
    }
    auto items = repository_.getWarehouseItems(client_id);
    int updated = 0;
    for (auto& item : items) {
        if (item.is_real_tracking && item.order_id == 0) {
            refreshWarehouseItemUnlocked(item);
            ++updated;
        }
    }
    return updated;
}

WarehouseItem LogisticService::confirmWarehouseItemArrival(int client_id, int item_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    Client client;
    if (!findClient(client_id, client)) throw std::invalid_argument("Клиент не найден");
    auto items = repository_.getWarehouseItems(client_id);
    for (auto& item : items) {
        if (item.id == item_id) {
            if (!item.is_real_tracking) {
                throw std::invalid_argument("Прибытие учебного трека определяется таймером");
            }
            if (item.order_id > 0) {
                throw std::logic_error("Товар уже включён в посылку");
            }
            const auto now = std::time(nullptr);
            if (item.arrives_at > now) item.arrives_at = now;
            if (item.tracking_status.empty() || item.tracking_status == "NotFound") {
                item.tracking_status = "Delivered";
            }
            item.last_event = "Прибытие на склад подтверждено";
            if (!repository_.updateWarehouseItemTracking(item)) {
                throw std::runtime_error("Не удалось подтвердить прибытие товара");
            }
            return item;
        }
    }
    throw std::invalid_argument("Товар на складе не найден");
}

int LogisticService::createShipment(int client_id, const std::vector<int>& item_ids,
    const std::string& destination, const Coordinates* coordinates, DeliveryTariff tariff) {
    Order order;
    if (!createOrderInternal(client_id, 0, order, destination, coordinates, &item_ids, tariff))
        throw std::invalid_argument("Клиент не найден");
    return order.Get_id();
}

bool LogisticService::createOrderInternal(int client_id, double weight_kg, Order& created_order,
    const std::string& destination, const Coordinates* known_coordinates,
    const std::vector<int>* item_ids, DeliveryTariff tariff)
{
    std::lock_guard<std::mutex> lock(mutex_);
    Client client;
    if (!findClient(client_id, client))
        return false;

    if (item_ids) {
        const std::set<int> selected(item_ids->begin(), item_ids->end());
        if (selected.empty() || selected.size() != item_ids->size())
            throw std::invalid_argument("Выберите товары для посылки без повторений");
        const auto items = repository_.getWarehouseItems(client_id);
        weight_kg = 0;
        for (int id : selected) {
            const auto found = std::find_if(items.begin(), items.end(),
                [id](const WarehouseItem& item) { return item.id == id; });
            if (found == items.end() || !found->available())
                throw std::invalid_argument("Выбранный товар недоступен на вашем складе");
            weight_kg += found->weight_kg;
        }
    }

    Transport transport = selectTransport(weight_kg);
    if (item_ids && tariff == DeliveryTariff::Economy) {
        if (weight_kg > truck_capacity_kg)
            throw std::invalid_argument("Вес груза превышает грузоподъемность транспорта");
        transport = Transport::Truck;
    } else if (item_ids && tariff == DeliveryTariff::Express) {
        if (weight_kg > car_capacity_kg)
            throw std::invalid_argument("Экспресс доступен для посылок до 20 кг");
        transport = Transport::Car;
    }
    Coordinates destination_coords = client.Get_coords();
    if (!destination.empty()) {
        if (known_coordinates)
            destination_coords = *known_coordinates;
        else if (!geocoder_.geocode(destination, destination_coords))
            throw std::runtime_error("Не удалось определить адрес доставки");
    }
    const Courier courier = reserveCourier(transport);
    RouteResult route;
    if (!route_provider_.getRoute(warehouse_, destination_coords, route))
    {
        repository_.setCourierAvailable(courier.Get_id(), true);
        throw std::runtime_error("Не удалось построить маршрут");
    }

    Order order(0, client_id, courier.Get_id(), weight_kg, transport,
                OrderStatus::Assigned, std::time(nullptr), route,
                destination.empty() ? client.Get_address() : destination,
                item_ids ? tariff : DeliveryTariff::Standard,
                deliveryPriceUsd(weight_kg, route.distance_m / 1000.0,
                                 item_ids ? tariff : DeliveryTariff::Standard));
    try
    {
        order.Set_id(item_ids ? repository_.addShipment(order, *item_ids) : repository_.addOrder(order));
    }
    catch (...)
    {
        repository_.setCourierAvailable(courier.Get_id(), true);
        throw;
    }
    created_order = order;
    return true;
}

int LogisticService::createOrder(int client_id, double weight_kg,
                                 const std::string &destination, const Coordinates *coordinates)
{
    Order order;
    if (!createOrder(client_id, weight_kg, order, destination, coordinates))
        throw std::invalid_argument("Клиент с указанным ID не найден");
    return order.Get_id();
}

void LogisticService::cancelOrder(int order_id)
{
    std::lock_guard<std::mutex> lock(mutex_);
    Order order;
    if (!repository_.findOrder(order_id, order))
        throw std::invalid_argument("Заказ не найден");
    if (order.Get_status() == OrderStatus::Cancelled)
        return;
    if (order.Get_status() != OrderStatus::Created &&
        order.Get_status() != OrderStatus::Assigned)
        throw std::logic_error("Заказ уже начал доставляться");
    repository_.updateOrderStatus(order_id, OrderStatus::Cancelled);
    repository_.releaseWarehouseItems(order_id);
    if (order.Get_courier_id() > 0)
        repository_.setCourierAvailable(order.Get_courier_id(), true);
}

SimulationEngine::SimulationEngine(IRepository &repository,
                                   std::chrono::milliseconds step,
                                   double time_scale)
    : repository_(repository), step_(step), time_scale_(time_scale)
{
    if (step_ <= std::chrono::milliseconds(0))
        throw std::invalid_argument("Шаг симуляции должен быть положительным");
    if (!(time_scale_ > 0.0))
        throw std::invalid_argument("Масштаб времени должен быть положительным");
}

SimulationEngine::~SimulationEngine() { stop(); }

void SimulationEngine::subscribe(StatusHandler handler)
{
    if (!handler)
        throw std::invalid_argument("Обработчик события пуст");
    std::lock_guard<std::mutex> lock(mutex_);
    handlers_.push_back(std::move(handler));
}

void SimulationEngine::start()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (running_)
        return;
    stopping_ = false;
    running_ = true;
    worker_ = std::thread(&SimulationEngine::run, this);
}

void SimulationEngine::enqueue(int order_id)
{
    if (order_id <= 0)
        throw std::invalid_argument("Некорректный ID заказа");
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_orders_.push(order_id);
    }
    condition_.notify_all();
}

void SimulationEngine::start(int order_id)
{
    start();
    enqueue(order_id);
}

void SimulationEngine::stop()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_)
            return;
        stopping_ = true;
    }
    condition_.notify_all();
    if (worker_.joinable())
        worker_.join();
    std::lock_guard<std::mutex> lock(mutex_);
    running_ = false;
    processing_ = false;
}

bool SimulationEngine::running() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return running_;
}

std::chrono::milliseconds SimulationEngine::deliveryDelay(const Order &order) const
{
    double factor = order.Get_transport() == Transport::Truck ? truck_duration_factor : 1.0;
    if (order.Get_delivery_tariff() == DeliveryTariff::Economy)
        factor = 1.5;
    else if (order.Get_delivery_tariff() == DeliveryTariff::Express)
        factor = 0.65;
    const double simulated_seconds =
        order.Get_route().duration_s * factor / time_scale_;
    const auto delay = std::chrono::milliseconds(
        static_cast<long long>(simulated_seconds * 1000.0));
    // Надбавка за вес — реальные часы, масштабируется только время маршрута.
    return std::max(step_, delay) + LogisticService::weightDelay(order.Get_weight_kg());
}

void SimulationEngine::resumeActiveOrders()
{
    for (const Order &order : repository_.getActiveOrders())
    {
        if (order.Get_status() == OrderStatus::Assigned ||
            order.Get_status() == OrderStatus::InTransit)
            enqueue(order.Get_id());
    }
}

double SimulationEngine::deliveryProgress(const Order &order) const
{
    const auto elapsed = std::chrono::system_clock::now() -
        std::chrono::system_clock::from_time_t(order.Get_created_at()) - step_;
    return std::clamp(std::chrono::duration<double>(elapsed).count() /
                      std::chrono::duration<double>(deliveryDelay(order)).count(),
                      0.0, 1.0);
}

void SimulationEngine::waitUntilIdle()
{
    std::unique_lock<std::mutex> lock(mutex_);
    condition_.wait(lock, [this] {
        return pending_orders_.empty() && !processing_;
    });
}

std::vector<DeliveryJournalEntry> SimulationEngine::deliveryJournal(const Order& order,
    std::time_t now) const {
    using namespace std::chrono;
    std::vector<DeliveryJournalEntry> entries;
    const auto created = system_clock::from_time_t(order.Get_created_at());
    const auto current = system_clock::from_time_t(now);
    if (created > current) return entries;
    entries.push_back({order.Get_created_at(), "Посылка принята на складе в Minsk"});
    if (order.Get_status() == OrderStatus::Cancelled) {
        entries.push_back({0, "Отправка отменена, товары возвращены на склад"});
        return entries;
    }
    if (order.Get_status() == OrderStatus::Created) return entries;
    const auto departure = created + step_;
    if (departure > current) return entries;
    entries.push_back({system_clock::to_time_t(departure), "Посылка отправлена со склада"});
    const auto delay = deliveryDelay(order);
    auto checkpoints = order.Get_route().checkpoints;
    if (checkpoints.empty())
        checkpoints = {{"Транзитный пункт 1", 0.25}, {"Транзитный пункт 2", 0.50},
                       {"Транзитный пункт 3", 0.75}};
    std::sort(checkpoints.begin(), checkpoints.end(),
        [](const RouteCheckpoint& a, const RouteCheckpoint& b) { return a.fraction < b.fraction; });
    for (const auto& checkpoint : checkpoints) {
        if (!(checkpoint.fraction > 0 && checkpoint.fraction < 1)) continue;
        const auto passed = departure + milliseconds(static_cast<long long>(delay.count() * checkpoint.fraction));
        if (passed <= current)
            entries.push_back({system_clock::to_time_t(passed),
                "Пройдена контрольная точка: " + checkpoint.name});
    }
    const auto arrival = departure + delay;
    if (arrival <= current)
        entries.push_back({system_clock::to_time_t(arrival),
            "Посылка доставлена: " + order.Get_destination_address()});
    return entries;
}

bool SimulationEngine::sleepWhileActive(std::chrono::milliseconds duration)
{
    std::unique_lock<std::mutex> lock(mutex_);
    return !condition_.wait_for(lock, duration, [this] {
        return stopping_;
    });
}

void SimulationEngine::run()
{
    for (;;)
    {
        std::queue<int> batch;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            condition_.wait(lock, [this] {
                return stopping_ || !pending_orders_.empty();
            });
            if (stopping_)
                return;
            batch.swap(pending_orders_);
            processing_ = true;
        }
        while (!batch.empty()) {
            processOrder(batch.front());
            batch.pop();
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            processing_ = false;
        }
        condition_.notify_all();
        if (!sleepWhileActive(std::min(step_, std::chrono::milliseconds(100))))
            return;
    }
}

void SimulationEngine::changeStatus(Order &order, OrderStatus status)
{
    const OrderStatus old_status = order.Get_status();
    if (old_status == status)
        return;
    repository_.updateOrderStatus(order.Get_id(), status);
    order.Set_status(status);
    StatusEvent event(order.Get_id(), std::time(nullptr), old_status, status);

    std::vector<StatusHandler> handlers;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        handlers = handlers_;
    }
    for (const StatusHandler &handler : handlers)
        handler(event);
}

void SimulationEngine::processOrder(int order_id)
{
    Order order;
    if (!repository_.findOrder(order_id, order))
        return;

    if (order.Get_status() == OrderStatus::Assigned)
    {
        const auto departure = std::chrono::system_clock::from_time_t(
            order.Get_created_at()) + step_;
        if (std::chrono::system_clock::now() < departure) {
            enqueue(order_id);
            return;
        }
        changeStatus(order, OrderStatus::InTransit);
    }

    if (order.Get_status() == OrderStatus::InTransit)
    {
        if (deliveryProgress(order) < 1.0) {
            enqueue(order_id);
            return;
        }
        changeStatus(order, OrderStatus::Delivered);
        if (order.Get_courier_id() > 0)
            repository_.setCourierAvailable(order.Get_courier_id(), true);
    }
}
