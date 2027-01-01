// Places to test on, and the clock. Shared by the tests, the lab and the benchmark.
#pragma once
#include <pthread.h>
#include <stdlib.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

struct Place { double lat, lon; };

inline std::chrono::steady_clock::time_point now() { return std::chrono::steady_clock::now(); }
inline double since(std::chrono::steady_clock::time_point t) { return std::chrono::duration<double>(now() - t).count(); }
inline void quiet() { pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0); } // ask for a performance core
inline std::string load_average() { double l[3]; getloadavg(l, 3); char s[64]; snprintf(s, 64, "%.1f", l[0]); return s; }
inline double metres(double a, double o, double b, double p) { // great circle on a sphere of mean radius
  double k = M_PI / 180, x = std::sin((b - a) * k / 2), y = std::sin((p - o) * k / 2);
  return 2 * 6371008.8 * std::asin(std::min(1.0, std::sqrt(x * x + std::cos(a * k) * std::cos(b * k) * y * y)));
}

// "world": towns of power-law size scattered evenly over the sphere, exponential around each centre, with a fifth of
// all places anywhere at all. Some towns are put on the date line and close to each pole. "ocean": evenly spread.
// Names take a suffix: world-10m. Anything else is a file of latitude, longitude, labels, tab separated.
inline std::vector<Place> load(const std::string& name) {
  std::vector<Place> p; std::mt19937_64 r(20270101); auto u = [&] { return double(r() >> 11) * 0x1p-53; };
  bool world = name.rfind("world", 0) == 0, ocean = name.rfind("ocean", 0) == 0;
  if (!world && !ocean) { std::ifstream f(name); std::string l; while (std::getline(f, l)) { char* e; double a = strtod(l.c_str(), &e); p.push_back({a, strtod(e, nullptr)}); } if (p.empty()) { fprintf(stderr, "no places in %s\n", name.c_str()); exit(1); } return p; }
  size_t n = 1000000; if (size_t d = name.find('-'); d != name.npos) n = size_t(atof(name.c_str() + d + 1) * 1000000);
  auto anywhere = [&] { return Place{std::asin(2 * u() - 1) * 180 / M_PI, 360 * u() - 180}; };
  auto near = [&](Place c, double m) { double b = 2 * M_PI * u(), d = m / 6371008.8, k = M_PI / 180, a = std::asin(std::clamp(std::sin(c.lat * k) * std::cos(d) + std::cos(c.lat * k) * std::sin(d) * std::cos(b), -1.0, 1.0));
    double o = c.lon * k + std::atan2(std::sin(b) * std::sin(d) * std::cos(c.lat * k), std::cos(d) - std::sin(c.lat * k) * std::sin(a)); return Place{a / k, std::remainder(o / k, 360)}; };
  auto round7 = [](Place x) { return Place{std::round(x.lat * 1e7) / 1e7, std::round(x.lon * 1e7) / 1e7}; };
  if (ocean) { while (p.size() < n) p.push_back(round7(anywhere())); return p; }
  std::vector<Place> towns; std::vector<double> sum; double t = 0;
  for (int i = 0; i < 2000; i++) { Place c = anywhere(); if (i % 40 == 7) c.lon = i % 80 == 7 ? 180 : -179.99; if (i % 200 == 11) c.lat = i % 400 == 11 ? 89.95 : -89.9; towns.push_back(c); sum.push_back(t += 1 / (1.0 + i)); }
  while (p.size() < n) { if (u() < .2) { p.push_back(round7(anywhere())); continue; }
    size_t i = size_t(std::lower_bound(sum.begin(), sum.end(), u() * t) - sum.begin()); double spread = 12000 / std::sqrt(1 + double(i) / 20); // metres
    p.push_back(round7(near(towns[i], -spread * std::log((1 - u()) * (1 - u())))) ); }
  return p;
}
