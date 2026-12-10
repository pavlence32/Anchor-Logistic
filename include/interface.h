#pragma once
#include <string>
#include <vector>
#include "events.h"   
#include "models.h"    
#include "auth.h"

class IGeocoder
{
public:
    virtual ~IGeocoder() {}
    virtual bool geocode(const std::string &address, Coordinates &out) = 0;
};
class IRouteProvider
{
public:
    virtual ~IRouteProvider() {}
    virtual bool getRoute(Coordinates from, Coordinates to, RouteResult &out) = 0;
};
class ITrackingProvider
{
public:
    virtual ~ITrackingProvider() {}
    virtual bool isConfigured() const = 0;
    virtual bool registerTracking(const std::string &tracking_number) = 0;
    virtual bool getTrackingInfo(const std::string &tracking_number, TrackingInfo &out) = 0;
    virtual std::string lastError() const { return {}; }
};
class IRepository
{
public:
    virtual ~IRepository() {}
    virtual int addClient(const std::string &name, const std::string &phone,
                          const std::string &address, Coordinates coords) = 0;
    virtual bool findClient(int id, Client &out) = 0;
    virtual bool findClientByPhone(const std::string &phone, Client &out) = 0;
    virtual int addClientWithCredentials(const Client& client,
                                        const ClientCredentials& credentials) = 0;
    virtual bool findCredentials(const std::string& login, ClientCredentials& out) = 0;
    virtual std::vector<Courier> getCouriers() = 0;
    virtual void setCourierAvailable(int courier_id, bool value) = 0;
    virtual int addOrder(const Order &order) = 0;
    virtual bool findOrder(int id, Order &out) = 0;
    virtual void updateOrderStatus(int id, OrderStatus status) = 0;
    virtual int addCourier(const std::string &name, Transport transport, bool available) = 0;
    virtual std::vector<Order> getOrdersByClient(int client_id) = 0;
    // Заказы, которые ещё не завершены (Assigned / InTransit).
    virtual std::vector<Order> getActiveOrders() = 0;
    virtual int addWarehouseItem(const WarehouseItem &item) = 0;
    virtual std::vector<WarehouseItem> getWarehouseItems(int client_id) = 0;
    virtual bool hasWarehouseTrackingNumber(const std::string &tracking_number) = 0;
    virtual bool updateWarehouseItemTracking(const WarehouseItem &item) = 0;
    // Создание заказа и привязка товаров должны выполняться атомарно.
    virtual int addShipment(const Order &order, const std::vector<int> &item_ids) = 0;
    virtual void releaseWarehouseItems(int order_id) = 0;
};

class FixedGeocoder final : public IGeocoder
{
    Coordinates coordinates_;
public:
    explicit FixedGeocoder(Coordinates coordinates) : coordinates_(coordinates) {}
    bool geocode(const std::string &, Coordinates &out) override
    {
        out = coordinates_;
        return true;
    }
};

class FixedRouteProvider final : public IRouteProvider
{
    RouteResult route_;
    bool succeeds_;
public:
    explicit FixedRouteProvider(RouteResult route, bool succeeds = true)
        : route_(route), succeeds_(succeeds) {}
    bool getRoute(Coordinates, Coordinates, RouteResult &out) override
    {
        if (!succeeds_)
            return false;
        out = route_;
        return true;
    }
};
