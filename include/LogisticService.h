#pragma once

#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <string>
#include <optional>
#include <thread>
#include <vector>

#include "interface.h"

class ClientAlreadyRegistered : public std::runtime_error {
public:
    explicit ClientAlreadyRegistered(int id)
        : std::runtime_error("Вы уже зарегистрированы. Ваш ID: " + std::to_string(id)),
          client_id_(id) {}
    int clientId() const { return client_id_; }
private:
    int client_id_;
};

class LogisticService
{
public:
    static constexpr double car_capacity_kg = 20.0;
    static constexpr double truck_capacity_kg = 1000.0;

    LogisticService(IRepository &repository, IGeocoder &geocoder,
                    IRouteProvider &route_provider,
                    Coordinates warehouse = Coordinates{});

    Transport selectTransport(double weight_kg) const;
    double estimateDistanceKm(Coordinates destination) const;
    DeliveryQuote quoteDelivery(double weight_kg, Coordinates destination,
                                DeliveryTariff tariff) const;
    static double deliveryPriceUsd(double weight_kg, double distance_km,
                                   DeliveryTariff tariff);
    bool findClient(int client_id, Client &client) const;
    bool findClientByPhone(const std::string& phone, Client& client) const;
    int registerAccount(const std::string& name, const std::string& phone,
                        const std::string& address, const std::string& login,
                        const std::string& password, const Coordinates* coordinates = nullptr);
    bool authenticate(const std::string& login, const std::string& password, Client& client) const;
    int registerClient(const std::string &name, const std::string &phone,
                       const std::string &address, const Coordinates *coordinates = nullptr);
    int createOrder(int client_id, double weight_kg,
                    const std::string &destination = {}, const Coordinates *coordinates = nullptr);
    bool createOrder(int client_id, double weight_kg, Order &created_order,
                     const std::string &destination = {}, const Coordinates *coordinates = nullptr);
    void cancelOrder(int order_id);
    void setTrackingProvider(ITrackingProvider* provider);
    bool hasRealTracking() const;
    WarehouseItem registerWarehouseItem(int client_id, const std::string& tracking_number);
    WarehouseItem refreshWarehouseItem(int client_id, int item_id);
    int refreshAllWarehouseItems(int client_id);
    WarehouseItem confirmWarehouseItemArrival(int client_id, int item_id);
    static bool isSimulatedTrackingNumber(const std::string& normalized);
    static bool isValidRealTrackingNumber(const std::string& normalized);
    int createShipment(int client_id, const std::vector<int>& item_ids,
                       const std::string& destination = {}, const Coordinates* coordinates = nullptr,
                       DeliveryTariff tariff = DeliveryTariff::Standard);
    static constexpr int warehouse_time_scale = 60;
    static constexpr int warehouse_route_hours = 6;
    static std::chrono::hours weightDelay(double weight_kg);

private:
    IRepository &repository_;
    IGeocoder &geocoder_;
    IRouteProvider &route_provider_;
    ITrackingProvider *tracking_provider_{nullptr};
    Coordinates warehouse_;
    mutable std::mutex mutex_;

    void refreshWarehouseItemUnlocked(WarehouseItem& item);
    Courier reserveCourier(Transport transport);
    bool createOrderInternal(int client_id, double weight_kg, Order& created_order,
        const std::string& destination, const Coordinates* coordinates,
        const std::vector<int>* item_ids,
        DeliveryTariff tariff = DeliveryTariff::Standard);
};

struct DeliveryJournalEntry {
    std::time_t timestamp;
    std::string message;
};

class SimulationEngine
{
public:
    using StatusHandler = std::function<void(const StatusEvent &)>;

    static constexpr double truck_duration_factor = 1.3;
    static constexpr double default_time_scale = 60.0;

    explicit SimulationEngine(IRepository &repository,
                              std::chrono::milliseconds step =
                                  std::chrono::milliseconds(1000),
                              double time_scale = default_time_scale);
    ~SimulationEngine();

    void subscribe(StatusHandler handler);
    void start();
    void enqueue(int order_id);
    void start(int order_id);
    void stop();
    bool running() const;

    
    std::chrono::milliseconds deliveryDelay(const Order &order) const;
    double deliveryProgress(const Order &order) const;
    std::vector<DeliveryJournalEntry> deliveryJournal(const Order& order,
        std::time_t now = std::time(nullptr)) const;

    
    void resumeActiveOrders();

   
    void waitUntilIdle();

private:
    void run();
    void processOrder(int order_id);
    void changeStatus(Order &order, OrderStatus status);
    bool sleepWhileActive(std::chrono::milliseconds duration);

    IRepository &repository_;
    std::chrono::milliseconds step_;
    double time_scale_;
    mutable std::mutex mutex_;
    std::condition_variable condition_;
    std::queue<int> pending_orders_;
    std::vector<StatusHandler> handlers_;
    std::thread worker_;
    bool stopping_{false};
    bool running_{false};
    bool processing_{false};
};
