#pragma once
#include <string>
#include <vector>
#include <ctime>
#include "events.h"    

struct Coordinates
{
    double longitude;
    double latitude;
    Coordinates();
    Coordinates(double longitude, double latitude);
};

struct RouteCheckpoint {
    std::string name;
    double fraction = 0.0;
};

struct RouteResult
{
    double distance_m;
    double duration_s;
    std::vector<RouteCheckpoint> checkpoints;
    std::vector<Coordinates> geometry;
    RouteResult();
    RouteResult(double distance_m, double duration_s);
};

class Client
{
private:
    int id;
    std::string name;
    std::string phone;
    std::string address;
    Coordinates coords;
public:
    Client();
    Client(int id, std::string name, std::string phone, std::string address, Coordinates coords);
    int Get_id() const;
    std::string Get_name() const;
    std::string Get_phone() const;
    std::string Get_address() const;
    Coordinates Get_coords() const;
};

class Courier
{
private:
    int id;
    std::string name;
    Transport transport;
    bool available;
public:
    Courier();
    Courier(int id, std::string name, Transport transport, bool available);
    int Get_id() const;
    std::string Get_name() const;
    Transport Get_transport() const;
    bool Is_available() const;
    void Set_available(bool value);
};

class Vehicle
{
private:
    int id;
    Transport type;
    double capacity_kg;
    double speed_kmh;
    bool available;
public:
    Vehicle();
    Vehicle(int id, Transport type, double capacity_kg, double speed_kmh, bool available);
    int Get_id() const;
    Transport Get_type() const;
    double Get_capacity_kg() const;
    double Get_speed_kmh() const;
    bool Is_available() const;
    void Set_available(bool value);
};

class Order
{
private:
    int id;
    int client_id;
    int courier_id;
    double weight_kg;
    Transport transport;
    OrderStatus status;
    std::time_t created_at;
    RouteResult route;
    std::string destination_address;
    DeliveryTariff delivery_tariff;
    double delivery_price_usd;
public:
    Order();
    Order(int id, int client_id, int courier_id, double weight_kg, Transport transport,
          OrderStatus status, std::time_t created_at, RouteResult route,
          std::string destination_address = {},
          DeliveryTariff delivery_tariff = DeliveryTariff::Standard,
          double delivery_price_usd = 0.0);
    int Get_id() const;
    int Get_client_id() const;
    int Get_courier_id() const;
    double Get_weight_kg() const;
    Transport Get_transport() const;
    OrderStatus Get_status() const;
    std::time_t Get_created_at() const;
    RouteResult Get_route() const;
    const std::string& Get_destination_address() const;
    DeliveryTariff Get_delivery_tariff() const;
    double Get_delivery_price_usd() const;
    void Set_status(OrderStatus status);
    void Set_id(int value);
};

struct DeliveryQuote {
    DeliveryTariff tariff = DeliveryTariff::Standard;
    Transport transport = Transport::Car;
    double price_usd = 0.0;
    int eta_hours = 0;
    bool available = false;
    std::string unavailable_reason;
};

struct TrackingInfo {
    std::string carrier;
    std::string status;
    std::string last_event;
    bool delivered = false;
    int weight_kg = 0;
};

struct WarehouseItem {
    static constexpr std::time_t pending_arrival_time = 2147483647;

    int id = 0;
    int client_id = 0;
    std::string tracking_number;
    int weight_kg = 0;
    std::time_t registered_at = 0;
    std::time_t arrives_at = 0;
    int order_id = 0;
    bool is_real_tracking = false;
    std::string carrier;
    std::string tracking_status;
    std::string last_event;
    std::time_t last_synced_at = 0;

    bool available(std::time_t now = std::time(nullptr)) const {
        return order_id == 0 && arrives_at <= now;
    }
};
