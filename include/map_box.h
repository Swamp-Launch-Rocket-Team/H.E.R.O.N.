#pragma once
// map_box.h: the map's bounding box and the download declaration.
// No raylib.h and no windows.h here: map_download.cpp includes this next to <urlmon.h>,
// and map_image.h includes it next to raylib.h. The two must never meet in one file.
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <flight_stats.h>

const double MAP_RADIUS_M = 4000;
const int MAP_GRID = 2;
const int MAP_MAX_PX = 4096;

struct MapBox { double west, south, east, north; };

inline MapBox map_box_around(double pad_lat, double pad_lon){
    MapBox box;
    double dlat =  MAP_RADIUS_M / 111320;
    double dlon = MAP_RADIUS_M / (111320 * std::cos(deg_to_rad(pad_lat)));
    box.north = pad_lat + dlat;
    box.south = pad_lat - dlat;
    box.east = pad_lon + dlon;
    box.west = pad_lon - dlon;
    return box;
}

// How far (m) the point is inside the map, from the nearest edge; negative when it's outside.
inline double map_margin_m(const MapBox& b, double lat, double lon){
    double m_lat = 111320.0, m_lon = 111320.0 * std::cos(deg_to_rad(lat));
    return std::min({(lat - b.south) * m_lat, (b.north - lat) * m_lat,
                     (lon - b.west) * m_lon,  (b.east - lon) * m_lon});
}
// A saved map in folder (any <name>.jpg with its <name>.txt of bounds, as download_map writes them)
// with the point at least min_margin_m inside it; the one with the most room if several do.
inline bool find_saved_map(const std::string& folder, double lat, double lon, double min_margin_m,
                           std::string& jpg_path, std::string& txt_path){
    std::error_code ec;
    double best = -1e18;
    for(const auto& entry : std::filesystem::directory_iterator(folder, ec)){
        if(entry.path().extension() != ".txt") continue;
        std::filesystem::path jpg = entry.path();
        jpg.replace_extension(".jpg");
        if(!std::filesystem::exists(jpg, ec)) continue;
        std::ifstream file(entry.path());
        MapBox b;
        if(!(file >> b.west >> b.south >> b.east >> b.north)) continue;
        double margin = map_margin_m(b, lat, lon);
        if(margin >= min_margin_m && margin > best){
            best = margin;
            jpg_path = jpg.string();
            txt_path = entry.path().string();
        }
    }
    return best > -1e18;
}

// Downloads a USGS imagery JPG of `box` to jpg_path and writes its bounds to txt_path.
// Defined in map_download.cpp, because it needs windows.h.
bool download_map(MapBox box, const char* jpg_path, const char* txt_path);
