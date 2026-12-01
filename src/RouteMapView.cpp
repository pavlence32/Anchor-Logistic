#include "RouteMapView.h"
#include "RouteMap.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#if defined(__APPLE__)
#include <OpenGL/gl3.h>
#else
#include <GL/gl.h>
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#include "imgui.h"
#include <httplib.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include <stb_image.h>

namespace {
using Clock = std::chrono::steady_clock;

struct TileImage {
    std::vector<unsigned char> pixels;
    bool stale = false;
};

TileImage decode(const std::string& png) {
    if (png.empty() || png.size() > 2 * 1024 * 1024) return {};
    const auto* data = reinterpret_cast<const unsigned char*>(png.data());
    int w = 0, h = 0, channels = 0;
    if (!stbi_info_from_memory(data, static_cast<int>(png.size()), &w, &h, &channels) || w != 256 || h != 256)
        return {};
    unsigned char* pixels = stbi_load_from_memory(data, static_cast<int>(png.size()), &w, &h, &channels, 4);
    if (!pixels) return {};
    TileImage image;
    image.pixels.assign(pixels, pixels + 256 * 256 * 4);
    stbi_image_free(pixels);
    return image;
}

std::string readFile(const std::filesystem::path& path) {
    std::error_code ec;
    if (std::filesystem::file_size(path, ec) > 2 * 1024 * 1024 || ec) return {};
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

TileImage loadTile(const std::string& base, const std::string& key, const std::string& request) {
    // Разные провайдеры не должны использовать один набор кэшированных изображений.
    unsigned long long hash = 14695981039346656037ull;
    for (unsigned char c : base) { hash ^= c; hash *= 1099511628211ull; }
    const auto directory = std::filesystem::path("build") / "map-cache" / std::to_string(hash);
    const auto file = directory / (key + ".png");
    const auto meta = directory / (key + ".meta");
    const std::string cached = readFile(file);
    std::error_code ec;
    if (!cached.empty()) {
        const auto written = std::filesystem::last_write_time(file, ec);
        // Минимум 7 дней согласно политике OSM; запросов предварительной загрузки нет.
        if (!ec && std::filesystem::file_time_type::clock::now() - written < std::chrono::hours(24 * 7)) {
            auto image = decode(cached);
            if (!image.pixels.empty()) return image;
        }
    }
    httplib::Headers headers{{"User-Agent", "Anchor-Logistic/1.0 (+https://github.com/pavlence32/Anchor-Logistic)"}};
    if (!cached.empty()) {
        std::ifstream metadata(meta);
        std::string etag, modified;
        std::getline(metadata, etag); std::getline(metadata, modified);
        if (!etag.empty()) headers.emplace("If-None-Match", etag);
        if (!modified.empty()) headers.emplace("If-Modified-Since", modified);
    }
    httplib::Client client(base);
    client.set_connection_timeout(3, 0);
    client.set_read_timeout(3, 0);
    const auto response = client.Get(request, headers);
    if (response && response->status == 304 && !cached.empty()) {
        auto image = decode(cached);
        if (!image.pixels.empty()) {
            std::filesystem::last_write_time(file, std::filesystem::file_time_type::clock::now(), ec);
            return image;
        }
    }
    if (response && response->status == 200) {
        auto image = decode(response->body);
        if (!image.pixels.empty()) {
            std::filesystem::create_directories(directory, ec);
            std::ofstream output(file, std::ios::binary);
            output.write(response->body.data(), static_cast<std::streamsize>(response->body.size()));
            std::ofstream metadata(meta);
            metadata << response->get_header_value("ETag") << '\n' << response->get_header_value("Last-Modified") << '\n';
            return image;
        }
    }
    auto image = decode(cached);
    image.stale = true;
    return image;
}

ImVec2 screen(ImVec2 origin, MapPoint point) {
    return {origin.x + static_cast<float>(point.x), origin.y + static_cast<float>(point.y)};
}
}

struct RouteMapView::Impl {
    struct Tile {
        GLuint texture = 0;
        Clock::time_point retry_after{};
        unsigned long long last_used = 0;
        bool stale = false;
    };
    std::map<std::string, Tile> tiles;
    std::future<TileImage> pending;
    std::string pending_key;
    std::string base_url;
    unsigned long long frame = 0;

    Impl() {
        const char* configured = std::getenv("ANCHOR_TILE_SERVER");
        base_url = configured ? configured : "https://tile.openstreetmap.org";
    }

    void receive() {
        if (!pending.valid() || pending.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return;
        TileImage image;
        try { image = pending.get(); } catch (const std::exception&) {}
        if (tiles.size() >= 96) {
            auto oldest = std::min_element(tiles.begin(), tiles.end(),
                [](const auto& a, const auto& b) { return a.second.last_used < b.second.last_used; });
            if (oldest->second.texture) glDeleteTextures(1, &oldest->second.texture);
            tiles.erase(oldest);
        }
        auto& tile = tiles[pending_key];
        tile.last_used = frame;
        tile.stale = image.stale;
        tile.retry_after = Clock::now() + std::chrono::minutes(1);
        if (image.pixels.empty()) return;
        GLint previous = 0, alignment = 0, row_length = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row_length);
        glGenTextures(1, &tile.texture);
        glBindTexture(GL_TEXTURE_2D, tile.texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE, image.pixels.data());
        glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, row_length);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));
    }
};

RouteMapView::RouteMapView() : impl_(std::make_unique<Impl>()) {}
RouteMapView::~RouteMapView() = default;

void RouteMapView::clear() {
    for (auto& entry : impl_->tiles)
        if (entry.second.texture) glDeleteTextures(1, &entry.second.texture);
    impl_->tiles.clear();
}

void RouteMapView::draw(const RouteResult& route, double progress, Transport transport, bool cancelled) {
    if (route.geometry.size() < 2) {
        ImGui::TextWrapped("Для этого заказа геометрия маршрута не сохранена. Карта доступна для новых отправлений.");
        return;
    }
    const float width = std::clamp(ImGui::GetContentRegionAvail().x, 100.0f, 4096.0f);
    constexpr float height = 300;
    const auto layout = makeRouteMap(route.geometry, width, height, progress);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, height));
    if (!ImGui::IsItemVisible()) return; // Не скачиваем невидимые карты.
    auto& state = *impl_;
    ++state.frame;
    state.receive();
    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(origin, ImVec2(origin.x + width, origin.y + height), true);
    draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), IM_COL32(28, 43, 61, 255));
    int missing = 0;
    bool stale = false;
    for (const auto& map_tile : layout.tiles) {
        const std::string key = std::to_string(map_tile.zoom) + "_" + std::to_string(map_tile.x) + "_" + std::to_string(map_tile.y);
        auto& tile = state.tiles[key];
        tile.last_used = state.frame;
        const auto p = screen(origin, map_tile.screen);
        if (tile.texture) {
            draw->AddImage(static_cast<ImTextureID>(tile.texture), p, ImVec2(p.x + 256, p.y + 256));
            stale = stale || tile.stale;
        } else {
            ++missing;
            draw->AddRect(p, ImVec2(p.x + 256, p.y + 256), IM_COL32(70, 90, 110, 110));
            if (!state.pending.valid() && Clock::now() >= tile.retry_after) {
                state.pending_key = key;
                const std::string path = "/" + std::to_string(map_tile.zoom) + "/" + std::to_string(map_tile.x) + "/" + std::to_string(map_tile.y) + ".png";
                state.pending = std::async(std::launch::async,
                    [base = state.base_url, key, path] { return loadTile(base, key, path); });
            }
        }
    }
    std::vector<ImVec2> path;
    for (const auto& point : layout.path) path.push_back(screen(origin, point));
    draw->AddPolyline(path.data(), static_cast<int>(path.size()), IM_COL32(10, 25, 45, 230), 0, 7);
    draw->AddPolyline(path.data(), static_cast<int>(path.size()), IM_COL32(0, 135, 235, 255), 0, 4);
    const ImVec2 vehicle = screen(origin, layout.vehicle);
    std::vector<ImVec2> passed(path.begin(), path.begin() + static_cast<std::ptrdiff_t>(layout.vehicle_segment));
    passed.push_back(vehicle);
    draw->AddPolyline(passed.data(), static_cast<int>(passed.size()), IM_COL32(22, 185, 128, 255), 0, 4);
    const auto marker = [&](ImVec2 point, ImU32 color, const char* label) {
        draw->AddCircleFilled(point, 7, IM_COL32(255, 255, 255, 255));
        draw->AddCircleFilled(point, 5, color);
        const auto size = ImGui::CalcTextSize(label);
        const float x = std::clamp(point.x - size.x / 2, origin.x + 4, std::max(origin.x + 4, origin.x + width - size.x - 4));
        const float y = std::max(origin.y + 2, point.y - 28);
        draw->AddRectFilled(ImVec2(x - 3, y - 2), ImVec2(x + size.x + 3, y + size.y + 2), IM_COL32(10, 22, 37, 220), 3);
        draw->AddText(ImVec2(x, y), IM_COL32_WHITE, label);
    };
    marker(path.front(), IM_COL32(14, 165, 233, 255), "Склад");
    marker(path.back(), IM_COL32(249, 115, 22, 255), "Получатель");
    if (!cancelled) {
        // Значок транспорта нарисован векторно, отдельные изображения не нужны.
        draw->AddCircleFilled(vehicle, 18, IM_COL32(15, 30, 50, 230));
        const bool truck = transport == Transport::Truck;
        const float rear = truck ? 12.0f : 9.0f;
        draw->AddRectFilled(ImVec2(vehicle.x - rear, vehicle.y - 9), ImVec2(vehicle.x + 3, vehicle.y + 6), IM_COL32(56, 189, 248, 255), 2);
        draw->AddRectFilled(ImVec2(vehicle.x + 4, vehicle.y - 4), ImVec2(vehicle.x + 12, vehicle.y + 6), IM_COL32(125, 211, 252, 255), 2);
        draw->AddCircleFilled(ImVec2(vehicle.x - rear + 3, vehicle.y + 8), 3, IM_COL32_WHITE);
        draw->AddCircleFilled(ImVec2(vehicle.x + 8, vehicle.y + 8), 3, IM_COL32_WHITE);
    }
    const char* copyright = "© OpenStreetMap contributors";
    const auto text_size = ImGui::CalcTextSize(copyright);
    const ImVec2 credit(origin.x + width - text_size.x - 10, origin.y + height - text_size.y - 7);
    draw->AddRectFilled(ImVec2(credit.x - 4, credit.y - 2), ImVec2(origin.x + width, origin.y + height), IM_COL32(10, 22, 37, 225));
    draw->AddText(credit, IM_COL32_WHITE, copyright);
    draw->PopClipRect();
    if (missing > 0) ImGui::TextWrapped("Подложка загружается или недоступна. Линия маршрута сохранена локально.");
    else if (stale) ImGui::TextDisabled("Подложка из кэша: сеть недоступна.");
    ImGui::TextDisabled("Расчётное положение транспорта, не GPS.");
}
