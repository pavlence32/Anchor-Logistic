#pragma once

#include <ctime>
#include <string>
#include <vector>

// Данные Ship24 хранятся отдельно от учебной симуляции доставки.
// Статус delivered здесь означает доставку перевозчиком по его адресу,
// а не прибытие посылки на склад Anchor Logistic.
struct Ship24Event
{
    std::string event_id;
    std::string occurrence_datetime;
    std::time_t occurred_at = 0;
    int order = 0;
    std::string location;
    std::string description;
    std::string status_code;
    std::string status_category;
    std::string status_milestone;
};

struct Ship24Tracking
{
    std::string tracking_number;
    std::string tracker_id;
    std::string courier_code;
    std::string status_milestone;
    std::string status_code;
    std::string status_category;
    std::time_t updated_at = 0;
    std::vector<Ship24Event> events;
};

struct Ship24StoredTracking
{
    int id = 0;
    int client_id = 0;
    Ship24Tracking tracking;
};
