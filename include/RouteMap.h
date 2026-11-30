#pragma once

#include <vector>
#include "models.h"

struct MapPoint {
    double x = 0;
    double y = 0;
};

struct MapTile {
    int zoom;
    int x;
    int y;
    MapPoint screen;
};

// Экранные координаты относительно левого верхнего угла карты, без зависимости от ImGui.
struct RouteMapLayout {
    int zoom = 0;
    std::vector<MapPoint> path;
    std::vector<MapTile> tiles;
    MapPoint vehicle;
    std::size_t vehicle_segment = 0;
};

RouteMapLayout makeRouteMap(const std::vector<Coordinates>& geometry,
                           double width, double height, double progress);
