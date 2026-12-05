#pragma once

#include <sqlite3.h>
#include <string>

#include "events.h"

namespace db_internal {

constexpr int kBusyTimeoutMs = 3000;

inline std::string ColumnText(sqlite3_stmt* stmt, int column) {
    const unsigned char* text = sqlite3_column_text(stmt, column);
    if (text == nullptr) {
        return {};
    }
    return reinterpret_cast<const char*>(text);
}

inline const char* StatusToDb(OrderStatus status) {
    switch (status) {
        case OrderStatus::Created:
            return "Created";
        case OrderStatus::Assigned:
            return "Assigned";
        case OrderStatus::InTransit:
            return "InTransit";
        case OrderStatus::Delivered:
            return "Delivered";
        case OrderStatus::Cancelled:
            return "Cancelled";
    }

    return "Created";
}

inline const char* TransportToDb(Transport transport) {
    return transport == Transport::Truck ? "Truck" : "Car";
}

inline const char* DeliveryTariffToDb(DeliveryTariff tariff) {
    switch (tariff) {
        case DeliveryTariff::Economy: return "Economy";
        case DeliveryTariff::Express: return "Express";
        case DeliveryTariff::Standard: return "Standard";
    }
    return "Standard";
}

inline DeliveryTariff DeliveryTariffFromDb(const std::string& value) {
    if (value == "Economy") return DeliveryTariff::Economy;
    if (value == "Express") return DeliveryTariff::Express;
    return DeliveryTariff::Standard;
}

class StatementGuard {
public:
    explicit StatementGuard(sqlite3_stmt* stmt) : stmt_(stmt) {}
    ~StatementGuard() {
        if (stmt_ != nullptr) {
            sqlite3_finalize(stmt_);
        }
    }
    StatementGuard(const StatementGuard&) = delete;
    StatementGuard& operator=(const StatementGuard&) = delete;

private:
    sqlite3_stmt* stmt_;
};

}
