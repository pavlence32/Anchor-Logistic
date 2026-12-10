#include "ImGuiApp.h"

#include "GeocodingService.h"
#include "LogisticService.h"
#include "RoutingService.h"
#include "TrackingService.h"
#include "database.h"
#include "events.h"
#include "interface.h"

#include <iostream>
#include <string>
#include <vector>
#ifdef _WIN32
#include <conio.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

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

    int addClientWithCredentials(const Client& client, const ClientCredentials& credentials) override {
        return db_.AddClientWithCredentials(client, credentials);
    }

    bool findCredentials(const std::string& login, ClientCredentials& out) override {
        const auto found = db_.GetCredentials(login);
        if (!found) return false;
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
    bool hasWarehouseTrackingNumber(const std::string& tracking_number) override {
        return db_.HasWarehouseTrackingNumber(tracking_number);
    }
    bool updateWarehouseItemTracking(const WarehouseItem& item) override {
        return db_.UpdateWarehouseItemTracking(item);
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

std::string readPassword(const char* prompt) {
    std::cout << prompt << std::flush;
    std::string password;
#ifdef _WIN32
    for (int c; (c = _getch()) != '\r';) {
        if (c == 3 || c == EOF) throw std::runtime_error("Ввод отменён");
        if (c == '\b') { if (!password.empty()) password.pop_back(); }
        else if (c == 0 || c == 224) { _getch(); }
        else password += static_cast<char>(c);
    }
#else
    termios previous{};
    const bool terminal = isatty(STDIN_FILENO);
    if (terminal) {
        if (tcgetattr(STDIN_FILENO, &previous) != 0)
            throw std::runtime_error("Не удалось настроить терминал");
        termios hidden = previous;
        hidden.c_lflag &= ~ECHO;
        if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden) != 0)
            throw std::runtime_error("Не удалось скрыть ввод пароля");
    }
    const bool read = static_cast<bool>(std::getline(std::cin, password));
    if (terminal) tcsetattr(STDIN_FILENO, TCSAFLUSH, &previous);
    if (!read) throw std::runtime_error("Не удалось прочитать пароль");
#endif
    std::cout << '\n';
    return password;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 1 && (argc != 4 || std::string(argv[1]) != "--init-login")) {
        std::cerr << "Использование: anchor_logistic [--init-login ID LOGIN]\n";
        return 1;
    }
    Database db("logistics.db");
    if (!db.isOpen()) {
        std::cerr << "Не удалось открыть базу данных logistics.db\n";
        return 1;
    }

    if (argc == 4) {
        std::string password, confirmation;
        try {
            std::size_t end = 0;
            const int id = std::stoi(argv[2], &end);
            if (id <= 0 || end != std::string(argv[2]).size())
                throw std::invalid_argument("Некорректный ID");
            auth::normalizeLogin(argv[3]);
            if (!db.GetClient(id)) throw std::invalid_argument("Клиент с таким ID не найден");
            password = readPassword("Новый пароль: ");
            confirmation = readPassword("Повторите пароль: ");
            if (password != confirmation) throw std::invalid_argument("Пароли не совпадают");
            db.InitializeCredentials(id, argv[3], password);
            auth::clearPassword(password);
            auth::clearPassword(confirmation);
            std::cout << "Логин и пароль назначены. Теперь войдите в приложении.\n";
            return 0;
        } catch (const std::exception& e) {
            auth::clearPassword(password);
            auth::clearPassword(confirmation);
            std::cerr << e.what() << '\n';
            return 1;
        }
    }

    db.SeedInitialData();

    SqliteRepositoryAdapter repo(db);
    GeocodingService geocoder;
    RoutingService router;
    TrackingService tracker;

    const Coordinates warehouse(27.5615, 53.9045);
    LogisticService logistics(repo, geocoder, router, warehouse);
    logistics.setTrackingProvider(&tracker);
    SimulationEngine simulation(repo, std::chrono::seconds(30), 1.0);

    ImGuiApp app(
        1280, 820, "Anchor Logistic", logistics, repo, &simulation,
        [&router]() { return router.lastError(); });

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
