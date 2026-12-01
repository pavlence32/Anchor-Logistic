#include "RoutingService.h"

#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <algorithm>
#include <cmath>
#include <vector>

#include <httplib.h>
#include <nlohmann/json.hpp>

namespace {

bool readNumber(const nlohmann::json &value, double &out)
{
    if (!value.is_number())
        return false;
    out = value.get<double>();
    return true;
}

double distanceKm(Coordinates a, Coordinates b) {
    constexpr double rad = 3.141592653589793 / 180.0;
    const double lat = (b.latitude - a.latitude) * rad;
    const double lon = (b.longitude - a.longitude) * rad;
    const double h = std::sin(lat / 2) * std::sin(lat / 2) +
        std::cos(a.latitude * rad) * std::cos(b.latitude * rad) *
        std::sin(lon / 2) * std::sin(lon / 2);
    return 12742.0 * std::asin(std::sqrt(std::clamp(h, 0.0, 1.0)));
}

std::vector<RouteCheckpoint> routeCheckpoints(const nlohmann::json& route,
                                             std::vector<Coordinates>& points) {
    // Названия — ориентиры из небольшого справочника, а не GPS-события.
    struct City { const char* name; double lon; double lat; };
    static const City cities[] = {
        {"Minsk", 27.5615, 53.9045}, {"Brest", 23.6878, 52.0976},
        {"Grodno", 23.8258, 53.6694}, {"Gomel", 30.9754, 52.4345},
        {"Warsaw", 21.0122, 52.2297}, {"Vilnius", 25.2797, 54.6872},
        {"Riga", 24.1052, 56.9496}, {"Berlin", 13.4050, 52.5200},
        {"Prague", 14.4378, 50.0755}, {"Vienna", 16.3738, 48.2082},
        {"Paris", 2.3522, 48.8566}, {"London", -0.1276, 51.5072},
        {"Rome", 12.4964, 41.9028}, {"Madrid", -3.7038, 40.4168},
        {"Kyiv", 30.5234, 50.4501}, {"Moscow", 37.6173, 55.7558},
        {"Istanbul", 28.9784, 41.0082}, {"Tbilisi", 44.8271, 41.7151},
        {"Almaty", 76.8860, 43.2389}, {"Beijing", 116.4074, 39.9042},
        {"Shanghai", 121.4737, 31.2304}, {"Tokyo", 139.6917, 35.6895},
        {"Delhi", 77.2090, 28.6139}, {"Dubai", 55.2708, 25.2048},
        {"Cairo", 31.2357, 30.0444}, {"Nairobi", 36.8219, -1.2921},
        {"Cape Town", 18.4241, -33.9249}, {"New York", -74.0060, 40.7128},
        {"Chicago", -87.6298, 41.8781}, {"Los Angeles", -118.2437, 34.0522},
        {"Toronto", -79.3832, 43.6532}, {"Mexico City", -99.1332, 19.4326},
        {"Sao Paulo", -46.6333, -23.5505}, {"Buenos Aires", -58.3816, -34.6037},
        {"Sydney", 151.2093, -33.8688}, {"Melbourne", 144.9631, -37.8136}
    };
    if (route.contains("geometry") && route["geometry"].is_object() &&
        route["geometry"].contains("coordinates") && route["geometry"]["coordinates"].is_array()) {
        for (const auto& point : route["geometry"]["coordinates"]) {
            if (!point.is_array() || point.size() < 2 || !point[0].is_number() || !point[1].is_number())
                continue;
            const double lon = point[0].get<double>(), lat = point[1].get<double>();
            if (std::isfinite(lon) && std::isfinite(lat) && std::abs(lon) <= 180 && std::abs(lat) <= 90)
                points.emplace_back(lon, lat);
        }
    }
    std::vector<RouteCheckpoint> checkpoints;
    std::vector<double> cumulative(points.size(), 0.0);
    for (std::size_t i = 1; i < points.size(); ++i)
        cumulative[i] = cumulative[i - 1] + distanceKm(points[i - 1], points[i]);
    if (!cumulative.empty() && cumulative.back() > 0) {
        for (const auto& city : cities) {
            double nearest = 25.0;
            std::size_t index = 0;
            for (std::size_t i = 0; i < points.size(); ++i) {
                const double distance = distanceKm(points[i], Coordinates(city.lon, city.lat));
                if (distance < nearest) { nearest = distance; index = i; }
            }
            const double fraction = cumulative[index] / cumulative.back();
            if (nearest < 25.0 && fraction > 0.05 && fraction < 0.95)
                checkpoints.push_back({city.name, fraction});
        }
    }
    if (checkpoints.empty()) {
        checkpoints = {{"Транзитный пункт 1", 0.25}, {"Транзитный пункт 2", 0.50},
                       {"Транзитный пункт 3", 0.75}};
    }
    std::sort(checkpoints.begin(), checkpoints.end(),
        [](const RouteCheckpoint& a, const RouteCheckpoint& b) { return a.fraction < b.fraction; });
    return checkpoints;
}

}  // namespace

RoutingService::RoutingService(std::string base_url, int timeout_seconds)
    : base_url_(std::move(base_url)), timeout_seconds_(timeout_seconds)
{
    if (base_url_.empty())
        throw std::invalid_argument("Адрес OSRM не должен быть пустым");
    if (timeout_seconds_ <= 0)
        throw std::invalid_argument("Таймаут должен быть положительным");
}

bool RoutingService::parseResponse(const std::string &body, RouteResult &out)
{
    const nlohmann::json document =
        nlohmann::json::parse(body, nullptr, false);
    if (document.is_discarded() || !document.is_object())
        return false;
    if (!document.contains("code") || document.at("code") != "Ok")
        return false;
    if (!document.contains("routes") || !document.at("routes").is_array() ||
        document.at("routes").empty())
        return false;

    const nlohmann::json &route = document.at("routes").front();
    if (!route.is_object() || !route.contains("distance") ||
        !route.contains("duration"))
        return false;

    double distance = 0.0;
    double duration = 0.0;
    if (!readNumber(route.at("distance"), distance) ||
        !readNumber(route.at("duration"), duration))
        return false;

    out = RouteResult(distance, duration);
    out.checkpoints = routeCheckpoints(route, out.geometry);
    return true;
}

bool RoutingService::getRoute(Coordinates from, Coordinates to, RouteResult &out)
{
    last_error_.clear();

    std::ostringstream path;
    path << std::fixed << std::setprecision(6)
         << "/route/v1/driving/" << from.longitude << ',' << from.latitude
         << ';' << to.longitude << ',' << to.latitude
         << "?overview=simplified&geometries=geojson&alternatives=false&steps=false";

    httplib::Client client(base_url_);
    client.set_connection_timeout(timeout_seconds_, 0);
    client.set_read_timeout(timeout_seconds_, 0);

    const httplib::Result result =
        client.Get(path.str(), {{"Accept", "application/json"}});
    if (!result)
    {
        last_error_ = "Не удалось подключиться к OSRM: " +
                      httplib::to_string(result.error());
        return false;
    }
    if (result->status != 200)
    {
        last_error_ = "OSRM вернул HTTP-код " +
                      std::to_string(result->status);
        return false;
    }

    if (!parseResponse(result->body, out))
    {
        last_error_ = "Маршрут между точками не найден";
        return false;
    }
    return true;
}
