#pragma once

// Общие тестовые двойники для модульных тестов.
// Хранилище заменено потокобезопасной заглушкой, геокодер и маршрутизатор —
// управляемыми заглушками интерфейсов IGeocoder / IRouteProvider.

#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "LogisticService.h"
#include "interface.h"
#include "models.h"
#include "phone.h"

namespace test_support {

class FakeRepository final : public IRepository {
public:
    int addClient(const std::string &name, const std::string &phone,
                  const std::string &address, Coordinates coords) override {
        std::lock_guard<std::mutex> lock(mutex_);
        const int id = next_client_++;
        clients_[id] = Client(id, name, phone, address, coords);
        return id;
    }

    bool findClient(int id, Client &out) override {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = clients_.find(id);
        if (it == clients_.end())
            return false;
        out = it->second;
        return true;
    }

    bool findClientByPhone(const std::string& phone, Client& out) override {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& entry : clients_) {
            if (normalizePhone(entry.second.Get_phone()) == normalizePhone(phone)) {
                out = entry.second;
                return true;
            }
        }
        return false;
    }

    int addClientWithCredentials(const Client& client, const ClientCredentials& credentials) override {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto login = auth::normalizeLogin(credentials.login);
        if (credentials_.count(login)) throw std::invalid_argument("Этот логин уже занят");
        for (const auto& entry : clients_)
            if (normalizePhone(entry.second.Get_phone()) == normalizePhone(client.Get_phone()))
                throw std::invalid_argument("Этот телефон уже зарегистрирован");
        const int id = next_client_++;
        clients_[id] = Client(id, client.Get_name(), client.Get_phone(), client.Get_address(), client.Get_coords());
        credentials_[login] = {id, login, credentials.password_hash};
        return id;
    }

    bool findCredentials(const std::string& login, ClientCredentials& out) override {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = credentials_.find(login);
        if (it == credentials_.end()) return false;
        out = it->second;
        return true;
    }

    std::vector<Courier> getCouriers() override {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Courier> result;
        result.reserve(couriers_.size());
        for (const auto &entry : couriers_)
            result.push_back(entry.second);
        return result;
    }

    void setCourierAvailable(int courier_id, bool value) override {
        std::lock_guard<std::mutex> lock(mutex_);
        couriers_[courier_id].Set_available(value);
    }

    int addOrder(const Order &order) override {
        std::lock_guard<std::mutex> lock(mutex_);
        const int id = next_order_++;
        Order stored = order;
        stored.Set_id(id);
        orders_[id] = stored;
        return id;
    }

    bool findOrder(int id, Order &out) override {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = orders_.find(id);
        if (it == orders_.end())
            return false;
        out = it->second;
        return true;
    }

    void updateOrderStatus(int id, OrderStatus status) override {
        std::lock_guard<std::mutex> lock(mutex_);
        orders_[id].Set_status(status);
    }

    int addCourier(const std::string &name, Transport transport,
                   bool available) override {
        std::lock_guard<std::mutex> lock(mutex_);
        const int id = next_courier_++;
        couriers_[id] = Courier(id, name, transport, available);
        return id;
    }

    std::vector<Order> getOrdersByClient(int client_id) override {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Order> result;
        for (const auto &entry : orders_) {
            if (entry.second.Get_client_id() == client_id)
                result.push_back(entry.second);
        }
        return result;
    }

    std::vector<Order> getActiveOrders() override {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Order> result;
        for (const auto &entry : orders_) {
            const OrderStatus status = entry.second.Get_status();
            if (status == OrderStatus::Assigned || status == OrderStatus::InTransit)
                result.push_back(entry.second);
        }
        return result;
    }

    int addWarehouseItem(const WarehouseItem& item) override {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& entry : warehouse_) {
            if (entry.second.tracking_number == item.tracking_number)
                throw std::invalid_argument("Трек уже добавлен");
        }
        WarehouseItem stored = item;
        stored.id = next_item_++;
        warehouse_[stored.id] = stored;
        return stored.id;
    }

    std::vector<WarehouseItem> getWarehouseItems(int client_id) override {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<WarehouseItem> result;
        for (const auto& entry : warehouse_)
            if (entry.second.client_id == client_id) result.push_back(entry.second);
        return result;
    }

    bool hasWarehouseTrackingNumber(const std::string& tracking_number) override {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& entry : warehouse_)
            if (entry.second.tracking_number == tracking_number) return true;
        return false;
    }

    bool updateWarehouseItemTracking(const WarehouseItem& item) override {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = warehouse_.find(item.id);
        if (it == warehouse_.end() || it->second.client_id != item.client_id) return false;
        it->second.weight_kg = item.weight_kg;
        it->second.arrives_at = item.arrives_at;
        it->second.carrier = item.carrier;
        it->second.tracking_status = item.tracking_status;
        it->second.last_event = item.last_event;
        it->second.last_synced_at = item.last_synced_at;
        return true;
    }

    int addShipment(const Order& order, const std::vector<int>& ids) override {
        std::lock_guard<std::mutex> lock(mutex_);
        for (int id : ids) {
            const auto it = warehouse_.find(id);
            if (it == warehouse_.end() || !it->second.available() ||
                it->second.client_id != order.Get_client_id())
                throw std::invalid_argument("Товар недоступен");
        }
        const int order_id = next_order_++;
        Order stored = order;
        stored.Set_id(order_id);
        orders_[order_id] = stored;
        for (int id : ids) warehouse_[id].order_id = order_id;
        return order_id;
    }

    void releaseWarehouseItems(int order_id) override {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& entry : warehouse_)
            if (entry.second.order_id == order_id) entry.second.order_id = 0;
    }

    // Вспомогательные методы для проверок в тестах.
    Order order(int id) {
        std::lock_guard<std::mutex> lock(mutex_);
        return orders_.at(id);
    }

    Courier courier(int id) {
        std::lock_guard<std::mutex> lock(mutex_);
        return couriers_.at(id);
    }

    std::size_t orderCount() {
        std::lock_guard<std::mutex> lock(mutex_);
        return orders_.size();
    }

    std::size_t clientCount() {
        std::lock_guard<std::mutex> lock(mutex_);
        return clients_.size();
    }

private:
    std::mutex mutex_;
    std::map<int, Client> clients_;
    std::map<std::string, ClientCredentials> credentials_;
    std::map<int, Courier> couriers_;
    std::map<int, Order> orders_;
    int next_client_{1};
    int next_courier_{1};
    int next_order_{1};
    std::map<int, WarehouseItem> warehouse_;
    int next_item_{1};
};

class StubGeocoder final : public IGeocoder {
public:
    bool geocode(const std::string &address, Coordinates &out) override {
        ++calls;
        last_address = address;
        if (!succeeds)
            return false;
        out = coordinates;
        return true;
    }

    bool succeeds{true};
    Coordinates coordinates{30.123, 50.456};
    std::string last_address;
    int calls{0};
};

class StubRouteProvider final : public IRouteProvider {
public:
    bool getRoute(Coordinates from, Coordinates to, RouteResult &out) override {
        ++calls;
        last_from = from;
        last_to = to;
        if (!succeeds)
            return false;
        out = route;
        return true;
    }

    bool succeeds{true};
    RouteResult route{4200.0, 600.0};
    Coordinates last_from;
    Coordinates last_to;
    int calls{0};
};

class StubTrackingProvider final : public ITrackingProvider {
public:
    bool isConfigured() const override { return configured; }

    bool registerTracking(const std::string& tracking_number) override {
        ++register_calls;
        last_registered = tracking_number;
        if (!register_succeeds) return false;
        return true;
    }

    bool getTrackingInfo(const std::string& tracking_number, TrackingInfo& out) override {
        ++info_calls;
        last_queried = tracking_number;
        if (!info_succeeds) return false;
        out = info;
        return true;
    }

    std::string lastError() const override { return error; }

    bool configured{true};
    bool register_succeeds{true};
    bool info_succeeds{true};
    TrackingInfo info{"Belpost", "InTransit", "2026-12-10 08:30 | MINSK, BY — Покинуло сортировочный центр", false, 0};
    std::string error{"Ошибка тестового трекера"};
    std::string last_registered;
    std::string last_queried;
    int register_calls{0};
    int info_calls{0};
};

// Готовая связка «сервис + заглушки + один клиент» для тестов бизнес-логики.
struct Fixture {
    FakeRepository repository;
    StubGeocoder geocoder;
    StubRouteProvider router;
    LogisticService service{repository, geocoder, router,
                            Coordinates{27.5615, 53.9045}};
    int client_id{0};

    Fixture() {
        client_id = repository.addClient("Иван", "+375291112233", "Минск",
                                         Coordinates{27.6, 53.9});
    }

    int addCourier(const std::string &name, Transport transport,
                   bool available = true) {
        return repository.addCourier(name, transport, available);
    }
};

inline Order makeOrder(Transport transport, RouteResult route) {
    return Order(1, 1, 1, 10.0, transport, OrderStatus::Assigned,
                 std::time(nullptr), route);
}

}  // namespace test_support
