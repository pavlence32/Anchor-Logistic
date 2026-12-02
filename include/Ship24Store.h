#pragma once

#include "Ship24Service.h"
#include "database.h"

// Адаптер между Ship24Service и SQLite. Данные Ship24 хранятся в отдельных
// таблицах и не затрагивают clients/orders/warehouse_items.
class DatabaseShip24Store final : public IShip24Store
{
public:
    explicit DatabaseShip24Store(Database& database) : database_(database) {}

    std::optional<Ship24StoredTracking> findTracking(
        int client_id, const std::string& tracking_number) override {
        return database_.GetShip24Tracking(client_id, tracking_number);
    }

    std::vector<Ship24StoredTracking> listTrackings(int client_id) override {
        return database_.GetShip24Trackings(client_id);
    }

    bool saveTracking(const Ship24StoredTracking& record) override {
        return database_.SaveShip24Tracking(record);
    }

private:
    Database& database_;
};
