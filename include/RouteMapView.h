#pragma once

#include <memory>
#include "models.h"

// Владеет текстурами OpenGL. clear() вызывается до уничтожения контекста окна.
class RouteMapView {
public:
    RouteMapView();
    ~RouteMapView();
    void draw(const RouteResult& route, double progress, Transport transport, bool cancelled);
    void clear();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
