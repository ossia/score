#pragma once
#include <Dataset/Table.hpp>

#include <cmath>
#include <cstdint>

namespace Dataset::test
{
inline const char* const states[]{"idle", "walking", "running"};
constexpr int64_t stateRun = 400;
constexpr int64_t humidityGap0 = 1000, humidityGap1 = 1040;

//! Like a sensor log: 9 ms apart, six sensors, a state that changes every
//! 400 rows, an accelerometer; 40 rows without humidity, a battery reading
//! missing every 500 rows. `sign`: -1 mirrors every number.
inline TablePtr sensors(int64_t rows, float sign = 1.f)
{
  TableBuilder b{8};
  const char* names[]{"temperature", "humidity", "pressure", "light", "co2", "battery", "state", "accel"};
  const char* units[]{"°C", "%", "hPa", "lux", "ppm", "V", "", "m/s²"};
  for(int c = 0; c < 8; c++)
  {
    b.setName(c, names[c]);
    b.setUnit(c, units[c]);
  }
  b.reserve(rows);
  for(int64_t i = 0; i < rows; i++)
  {
    const double x = double(i);
    b.time(i * 9'000'000);
    b.number(0, sign * (21. + 2.5 * std::sin(x / 800.)), false);
    if(i >= humidityGap0 && i < humidityGap1)
      b.missing(1);
    else
      b.number(1, sign * (45. + 8. * std::sin(x / 1300. + 1.)), false);
    b.number(2, sign * (1013. + 1.5 * std::sin(x / 2000.)), false);
    b.number(3, sign * (300. + 280. * std::sin(x / 700.)), false);
    b.number(4, sign * (450. + 90. * std::sin(x / 1500.)), false);
    if(i % 500 == 250)
      b.missing(5);
    else
      b.number(5, sign * (4.15 - 0.5 * x / double(rows)), false);
    b.text(6, states[(i / stateRun) % 3]);
    // x is fast: it crosses its whole sub-lane under any label
    const float a[3]{
        sign * float(0.3 * std::sin(x / 5.)), sign * float(0.2 * std::cos(x / 70.)),
        sign * float(9.8 + 0.1 * std::sin(x / 30.))};
    b.list(7, a);
    b.endRow();
  }
  return b.finalize();
}

}
