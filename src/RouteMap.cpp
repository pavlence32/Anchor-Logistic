#include "RouteMap.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace {
constexpr double pi = 3.14159265358979323846;

MapPoint mercator(Coordinates point) {
    if (!std::isfinite(point.longitude) || !std::isfinite(point.latitude) ||
        std::abs(point.longitude) > 180 || std::abs(point.latitude) > 90)
        throw std::invalid_argument("Invalid map coordinates");
    const double lat = std::clamp(point.latitude, -85.05112878, 85.05112878) * pi / 180;
    return {(point.longitude + 180) / 360,
            (1 - std::asinh(std::tan(lat)) / pi) / 2};
}

double distance(Coordinates a, Coordinates b) {
    const double lat = (b.latitude - a.latitude) * pi / 180;
    const double lon = (b.longitude - a.longitude) * pi / 180;
    const double h = std::pow(std::sin(lat / 2), 2) +
        std::cos(a.latitude * pi / 180) * std::cos(b.latitude * pi / 180) * std::pow(std::sin(lon / 2), 2);
    return 2 * std::asin(std::sqrt(std::clamp(h, 0.0, 1.0)));
}
}

RouteMapLayout makeRouteMap(const std::vector<Coordinates>& geometry,
                           double width, double height, double progress) {
    RouteMapLayout result;
    if (!std::isfinite(width) || !std::isfinite(height) || width < 100 || height < 100 ||
        width > 4096 || height > 4096 || !std::isfinite(progress))
        throw std::invalid_argument("Invalid map viewport or progress");
    if (geometry.size() < 2) return result;
    std::vector<double> cumulative(geometry.size(), 0);
    for (std::size_t i = 0; i < geometry.size(); ++i) {
        auto point = mercator(geometry[i]);
        if (i > 0) {
            // Разворачиваем долготу на линии перемены дат, чтобы не рисовать путь через весь мир.
            point.x += std::round(result.path.back().x - point.x);
            cumulative[i] = cumulative[i - 1] + distance(geometry[i - 1], geometry[i]);
        }
        result.path.push_back(point);
    }
    double left = result.path[0].x, right = left, top = result.path[0].y, bottom = top;
    for (const auto& point : result.path) {
        left = std::min(left, point.x); right = std::max(right, point.x);
        top = std::min(top, point.y); bottom = std::max(bottom, point.y);
    }
    constexpr double padding = 38;
    const double fit = std::min((width - padding * 2) / (256 * std::max(right - left, 1e-10)),
                                (height - padding * 2) / (256 * std::max(bottom - top, 1e-10)));
    result.zoom = std::clamp(static_cast<int>(std::floor(std::log2(std::max(fit, 1e-10)))), 0, 16);
    const int count = 1 << result.zoom;
    const double scale = 256.0 * count;
    const double origin_x = (left + right) * scale / 2 - width / 2;
    const double origin_y = (top + bottom) * scale / 2 - height / 2;
    for (auto& point : result.path) {
        point.x = point.x * scale - origin_x;
        point.y = point.y * scale - origin_y;
    }
    for (int y = std::max(0, static_cast<int>(std::floor(origin_y / 256)));
         y <= std::min(count - 1, static_cast<int>(std::floor((origin_y + height) / 256))); ++y) {
        for (int x = static_cast<int>(std::floor(origin_x / 256));
             x <= static_cast<int>(std::floor((origin_x + width) / 256)); ++x) {
            result.tiles.push_back({result.zoom, (x % count + count) % count, y,
                {x * 256.0 - origin_x, y * 256.0 - origin_y}});
        }
    }
    const double target = std::clamp(progress, 0.0, 1.0) * cumulative.back();
    std::size_t segment = 1;
    while (segment + 1 < cumulative.size() && cumulative[segment] < target) ++segment;
    const double length = cumulative[segment] - cumulative[segment - 1];
    const double t = length > 0 ? (target - cumulative[segment - 1]) / length : 0;
    const auto a = result.path[segment - 1], b = result.path[segment];
    result.vehicle = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
    result.vehicle_segment = segment;
    return result;
}
