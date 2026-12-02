#include "ImGuiApp.h"

#include "GeocodingService.h"
#include "LogisticService.h"
#include "RoutingService.h"
#include "Ship24Client.h"
#include "Ship24Service.h"
#include "Ship24Store.h"
#include "database.h"
#include "events.h"
#include "interface.h"

#include <iostream>
#include <string>
#include <vector>

namespace {

class SqliteRepositoryAdapter final : public IRepository {
public:
    explicit SqliteRepositoryAdapter(Database& db) : db_(db) {}

    int addClient(const std::string& name, const std::string& phone,
                  const std::string& address, Coordinates coords) override {
        const int id = db_.AddClient(Client(0, name, phone, address, coords));
        if (id <= 0) throw std::runtime_error("Не удалось сохранить клиента");
        return id;
    }

    bool findClient(int id, Client& out) override {
        auto found = db_.GetClient(id);
        if (!found.has_value()) {
            return false;
        }
        out = *found;
        return true;
    }

    std::vector<Courier> getCouriers() override {
        return db_.GetAllCouriers();
    }

    bool findClientByPhone(const std::string& phone, Client& out) override {
        const auto found = db_.GetClientByPhone(phone);
        if (!found) return false;
        out = *found;
        return true;
    }

    void setCourierAvailable(int courier_id, bool value) override {
        db_.UpdateCourierAvailability(courier_id, value);
    }

    int addOrder(const Order& order) override {
        const int id = db_.AddOrder(order);
        if (id <= 0) throw std::runtime_error("Не удалось сохранить заказ");
        return id;
    }

    bool findOrder(int id, Order& out) override {
        auto found = db_.GetOrder(id);
        if (!found.has_value()) {
            return false;
        }
        out = *found;
        return true;
    }

    void updateOrderStatus(int id, OrderStatus status) override {
        db_.UpdateOrderStatus(id, status);
    }

    int addCourier(const std::string& name, Transport transport,
                   bool available) override {
        return db_.AddCourier(Courier(0, name, transport, available));
    }

    std::vector<Order> getOrdersByClient(int client_id) override {
        return db_.GetOrdersByClient(client_id);
    }

    std::vector<Order> getActiveOrders() override {
        return db_.GetActiveOrders();
    }

    int addWarehouseItem(const WarehouseItem& item) override { return db_.AddWarehouseItem(item); }
    std::vector<WarehouseItem> getWarehouseItems(int client_id) override {
        return db_.GetWarehouseItems(client_id);
    }
    int addShipment(const Order& order, const std::vector<int>& ids) override {
        return db_.AddShipment(order, ids);
    }
    void releaseWarehouseItems(int order_id) override {
        if (!db_.ReleaseWarehouseItems(order_id)) throw std::runtime_error("Не удалось вернуть товары на склад");
    }

private:
    Database& db_;
};

}  // namespace

int main() {
    Database db("logistics.db");
    if (!db.isOpen()) {
        std::cerr << "Не удалось открыть базу данных logistics.db\n";
        return 1;
    }

    db.SeedInitialData();

    SqliteRepositoryAdapter repo(db);
    GeocodingService geocoder;
    RoutingService router;

    const Coordinates warehouse(27.5615, 53.9045);
    LogisticService logistics(repo, geocoder, router, warehouse);
    SimulationEngine simulation(repo, std::chrono::seconds(30), 1.0);

    // Ship24 подключается отдельно от учебной симуляции. Ключ читается только
    // из окружения; при его отсутствии интерфейс покажет понятное сообщение.
    Ship24Client ship24_client(Ship24Client::apiKeyFromEnvironment());
    DatabaseShip24Store ship24_store(db);
    Ship24Service ship24_service(ship24_client, ship24_store);

    ImGuiApp app(
        1280, 820, "Anchor Logistic", logistics, repo, &simulation,
        [&router]() { return router.lastError(); }, &ship24_service);

    if (!app.init()) {
        std::cerr << "Не удалось инициализировать интерфейс ImGui\n";
        return 1;
    }

    simulation.subscribe([&app](const StatusEvent& event) {
        app.pushStatusLog(
            "Заказ #" + std::to_string(event.Get_order()) + ": " +
            std::string(toString(event.Get_oldstatus())) + " -> " +
            std::string(toString(event.Get_newstatus())));
    });

    simulation.resumeActiveOrders();
    simulation.start();
    app.run();
    simulation.stop();
    return 0;
}
