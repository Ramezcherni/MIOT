// Wokwi Custom Chip - BME280 (I2C, address 0x77)
// Register map compatible with Adafruit_BME280 (chip ID 0x60, calibration,
// data registers 0xF7..0xFE, soft reset 0xE0).
//
// SPDX-License-Identifier: MIT

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "wokwi-api.h"

const uint8_t BME280_BASE_ADDRESS = 0x77;
const float SEA_LEVEL_PRESSURE = 1013.25;
const float SEA_LEVEL_PRESSURE_PA = 101325.0;

// Calibration constants (dig_T1 .. dig_H6)
const int32_t dig_T1 = 0x6EA0;
const int32_t dig_T2 = (int16_t)0x68A7;
const int32_t dig_T3 = (int16_t)0x0032;

const int32_t dig_P1 = 0x928B;
const int32_t dig_P2 = (int16_t)0xD66E;
const int32_t dig_P3 = (int16_t)0x0BD0;
const int32_t dig_P4 = (int16_t)0x248B;
const int32_t dig_P5 = (int16_t)0xFF55;
const int32_t dig_P6 = (int16_t)0xFFF9;
const int32_t dig_P7 = (int16_t)0x300C;
const int32_t dig_P8 = (int16_t)0xD120;
const int32_t dig_P9 = (int16_t)0x1388;

const int32_t dig_H1 = 0x4B;
const int32_t dig_H2 = (int16_t)0x0156;
const int32_t dig_H3 = 0x00;
const int32_t dig_H4 = (int16_t)0x16F;
const int32_t dig_H5 = (int16_t)0x032;
const int32_t dig_H6 = 0x1E;

typedef struct
{
  uint32_t temp_attr;
  uint32_t humidity_attr;
  uint32_t pressure_attr;
  timer_t update_timer;
  uint8_t regs[256];
  uint8_t reg_addr;
  bool first_write_byte;
} chip_state_t;

static bool on_i2c_connect(void *user_ctx, uint32_t address, bool read);
static void on_i2c_disconnect(void *user_ctx);
static uint8_t on_i2c_read(void *user_ctx);
static bool on_i2c_write(void *user_ctx, uint8_t data);
static void update_timer_event(void *user_data);

// ------------------------------------------------------------------ Math

double compensate_temperature(uint32_t adc_T)
{
  double var1;
  double var2;
  double temperature;
  double temperature_min = -40;
  double temperature_max = 85;

  var1 = ((double)adc_T) / 16384.0 - ((double)dig_T1) / 1024.0;
  var1 = var1 * ((double)dig_T2);
  var2 = (((double)adc_T) / 131072.0 - ((double)dig_T2) / 8192.0);
  var2 = (var2 * var2) * ((double)dig_T3);
  temperature = (var1 + var2) / 5120.0;

  if (temperature < temperature_min)
  {
    temperature = temperature_min;
  }
  else if (temperature > temperature_max)
  {
    temperature = temperature_max;
  }

  return temperature;
}

double tfine(uint32_t adc_T)
{
  double var1;
  double var2;

  var1 = ((double)adc_T) / 16384.0 - ((double)dig_T1) / 1024.0;
  var1 = var1 * ((double)dig_T2);
  var2 = (((double)adc_T) / 131072.0 - ((double)dig_T2) / 8192.0);
  var2 = (var2 * var2) * ((double)dig_T3);
  return (int32_t)(var1 + var2);
}

uint32_t reverse_compensate_temperature(double temperature)
{
  double sum = temperature * 5120;
  double const2 = ((double)dig_T2) / 8192.0;
  double const3 = (double)dig_T3;
  double a = const3 / (131072.0 * 131072.0);
  double b = 1 / 16384.0 * (double)dig_T2 - 2 * const3 / 131072.0 * const2;
  double c = const3 * const2 * const2 - sum - (double)dig_T1 / 1024.0 * (double)dig_T2;

  double discriminant = b * b - 4 * a * c;
  double root =
      discriminant > 0
          ? fmax((-b + sqrt(discriminant)) / (2 * a), (-b - sqrt(discriminant)) / (2 * a))
          : -b / (2 * a);

  double adc = round(root);
  if (adc < 0) adc = 0;
  if (adc > 0xFFFFF) adc = 0xFFFFF;
  return (uint32_t)adc;
}

double compensate_pressure(uint32_t adc_P, double t_fine)
{
  double var1;
  double var2;
  double var3;
  double pressure;
  double pressure_min = 30000.0;
  double pressure_max = 110000.0;

  var1 = ((double)t_fine / 2.0) - 64000.0;
  var2 = var1 * var1 * ((double)dig_P6) / 32768.0;
  var2 = var2 + var1 * ((double)dig_P5) * 2.0;
  var2 = (var2 / 4.0) + (((double)dig_P4) * 65536.0);
  var3 = ((double)dig_P3) * var1 * var1 / 524288.0;
  var1 = (var3 + ((double)dig_P2) * var1) / 524288.0;
  var1 = (1.0 + var1 / 32768.0) * ((double)dig_P1);

  if (var1 > 0.0)
  {
    double const1 = 6250.0 / var1;
    double const2 = var2 / 4096.0;
    double const9 = (double)dig_P9 / 2147483648.0;
    double const7 = (double)dig_P7;
    double const8 = (double)dig_P8 / 32768.0;

    double pressureA = 1048576.0 - (double)adc_P;
    double pressureB = (pressureA - const2) * const1;
    var1 = const9 * pressureB * pressureB;
    var2 = pressureB * const8;
    pressure = pressureB + (var1 + var2 + const7) / 16.0;

    if (pressure < pressure_min)
    {
      pressure = pressure_min;
    }
    else if (pressure > pressure_max)
    {
      pressure = pressure_max;
    }
  }
  else
  {
    pressure = pressure_min;
  }

  return pressure;
}

uint32_t reverse_compensate_pressure(double pressure, double t_fine)
{
  double var1;
  double var2;
  double var3;

  var1 = ((double)t_fine / 2.0) - 64000.0;
  var2 = var1 * var1 * ((double)dig_P6) / 32768.0;
  var2 = var2 + var1 * ((double)dig_P5) * 2.0;
  var2 = (var2 / 4.0) + (((double)dig_P4) * 65536.0);
  var3 = ((double)dig_P3) * var1 * var1 / 524288.0;
  var1 = (var3 + ((double)dig_P2) * var1) / 524288.0;
  var1 = (1.0 + var1 / 32768.0) * ((double)dig_P1);

  double const1 = 6250.0 / var1;
  double const2 = var2 / 4096.0;
  double const9 = (double)dig_P9 / 2147483648.0;
  double const7 = (double)dig_P7;
  double const8 = (double)dig_P8 / 32768.0;

  double a = const9 / 16.0;
  double b = const8 / 16.0 + 1.0;
  double c = const7 / 16.0 - pressure;

  double discriminant = b * b - 4 * a * c;
  double pressureB =
      discriminant > 0
          ? fmax((-b + sqrt(discriminant)) / (2 * a), (-b - sqrt(discriminant)) / (2 * a))
          : -b / (2 * a);
  double pressureA = pressureB / const1 + const2;
  double adc = round(1048576.0 - pressureA);
  if (adc < 0) adc = 0;
  if (adc > 0xFFFFF) adc = 0xFFFFF;
  return (uint32_t)adc;
}

double compensate_humidity(uint32_t adc_H, double t_fine)
{
  double humidity;
  double humidity_min = 0.0;
  double humidity_max = 100.0;
  double var1;
  double var2;
  double var3;
  double var4;
  double var5;
  double var6;

  var1 = ((double)t_fine) - 76800.0;
  var2 = (((double)dig_H4) * 64.0 + (((double)dig_H5) / 16384.0) * var1);
  var3 = adc_H - var2;
  var4 = ((double)dig_H2) / 65536.0;
  var5 = (1.0 + (((double)dig_H3) / 67108864.0) * var1);
  var6 = 1.0 + (((double)dig_H6) / 67108864.0) * var1 * var5;
  double var7 = var3 * var4 * (var5 * var6);
  humidity = var7 * (1.0 - ((double)dig_H1) * var7 / 524288.0);

  if (humidity > humidity_max)
  {
    humidity = humidity_max;
  }
  else if (humidity < humidity_min)
  {
    humidity = humidity_min;
  }

  return humidity;
}

uint32_t reverse_compensate_humidity(double humidity, double t_fine)
{
  double var1 = ((double)t_fine) - 76800.0;
  double var2 = (((double)dig_H4) * 64.0 + (((double)dig_H5) / 16384.0) * var1);
  double var4 = ((double)dig_H2) / 65536.0;
  double var5 = (1.0 + (((double)dig_H3) / 67108864.0) * var1);
  double var6 = 1.0 + (((double)dig_H6) / 67108864.0) * var1 * var5;

  double a = -((double)dig_H1) / 524288.0;
  double b = 1.0;
  double c = -humidity;
  double discriminant = b * b - 4 * a * c;
  double var7 =
      discriminant > 0
          ? fmin((-b + sqrt(discriminant)) / (2 * a), (-b - sqrt(discriminant)) / (2 * a))
          : -b / (2 * a);
  double var3 = var7 / (var4 * (var5 * var6));

  double adc = round(var3 + var2);
  if (adc < 0) adc = 0;
  if (adc > 0xFFFF) adc = 0xFFFF;
  return (uint32_t)adc;
}

// ------------------------------------------------------------------ Registers

static void set_u16_le(uint8_t *regs, uint8_t addr, uint16_t value)
{
  regs[addr] = (uint8_t)(value & 0xFF);
  regs[addr + 1] = (uint8_t)(value >> 8);
}

static void init_registers(chip_state_t *chip)
{
  memset(chip->regs, 0, sizeof(chip->regs));

  // Calibration data, 0x88..0xA1
  set_u16_le(chip->regs, 0x88, (uint16_t)dig_T1);
  set_u16_le(chip->regs, 0x8A, (uint16_t)dig_T2);
  set_u16_le(chip->regs, 0x8C, (uint16_t)dig_T3);
  set_u16_le(chip->regs, 0x8E, (uint16_t)dig_P1);
  set_u16_le(chip->regs, 0x90, (uint16_t)dig_P2);
  set_u16_le(chip->regs, 0x92, (uint16_t)dig_P3);
  set_u16_le(chip->regs, 0x94, (uint16_t)dig_P4);
  set_u16_le(chip->regs, 0x96, (uint16_t)dig_P5);
  set_u16_le(chip->regs, 0x98, (uint16_t)dig_P6);
  set_u16_le(chip->regs, 0x9A, (uint16_t)dig_P7);
  set_u16_le(chip->regs, 0x9C, (uint16_t)dig_P8);
  set_u16_le(chip->regs, 0x9E, (uint16_t)dig_P9);
  chip->regs[0xA1] = (uint8_t)dig_H1;

  // Calibration data, 0xE1..0xE7
  set_u16_le(chip->regs, 0xE1, (uint16_t)dig_H2);
  chip->regs[0xE3] = (uint8_t)dig_H3;
  chip->regs[0xE4] = (uint8_t)(((dig_H5 & 0x0F) << 4) | (dig_H4 & 0x0F));
  chip->regs[0xE5] = (uint8_t)((dig_H4 >> 4) & 0xFF);
  chip->regs[0xE6] = (uint8_t)((dig_H5 >> 4) & 0xFF);
  chip->regs[0xE7] = (uint8_t)dig_H6;

  chip->regs[0xD0] = 0x60; // Chip ID: BME280
  chip->regs[0xD1] = 0x00; // Version
  chip->regs[0xF2] = 0x01;
  chip->regs[0xF3] = 0x00; // Status: measurement done
  chip->regs[0xF4] = 0x25;
  chip->regs[0xF5] = 0x00;
}

static void update_measurement(chip_state_t *chip)
{
  float temperature = attr_read_float(chip->temp_attr);
  float humidity = attr_read_float(chip->humidity_attr);
  float pressure_hpa = attr_read_float(chip->pressure_attr);

  if (isnan(temperature)) temperature = 22.0f;
  if (isnan(humidity)) humidity = 20.0f;
  if (isnan(pressure_hpa)) pressure_hpa = SEA_LEVEL_PRESSURE;

  if (temperature < -40.0f) temperature = -40.0f;
  if (temperature > 85.0f) temperature = 85.0f;
  if (humidity < 0.0f) humidity = 0.0f;
  if (humidity > 100.0f) humidity = 100.0f;
  if (pressure_hpa < 300.0f) pressure_hpa = 300.0f;
  if (pressure_hpa > 1100.0f) pressure_hpa = 1100.0f;

  uint32_t adc_T = reverse_compensate_temperature(temperature);
  double t_fine = tfine(adc_T);
  uint32_t adc_P = reverse_compensate_pressure((double)pressure_hpa * 100.0, t_fine);
  uint32_t adc_H = reverse_compensate_humidity(humidity, t_fine);

  // Pressure data, 0xF7..0xF9 (20-bit, left aligned)
  chip->regs[0xF7] = (uint8_t)((adc_P >> 12) & 0xFF);
  chip->regs[0xF8] = (uint8_t)((adc_P >> 4) & 0xFF);
  chip->regs[0xF9] = (uint8_t)((adc_P << 4) & 0xF0);

  // Temperature data, 0xFA..0xFC (20-bit, left aligned)
  chip->regs[0xFA] = (uint8_t)((adc_T >> 12) & 0xFF);
  chip->regs[0xFB] = (uint8_t)((adc_T >> 4) & 0xFF);
  chip->regs[0xFC] = (uint8_t)((adc_T << 4) & 0xF0);

  // Humidity data, 0xFD..0xFE (16-bit)
  chip->regs[0xFD] = (uint8_t)((adc_H >> 8) & 0xFF);
  chip->regs[0xFE] = (uint8_t)(adc_H & 0xFF);
}

// ------------------------------------------------------------------ I2C

bool on_i2c_connect(void *user_ctx, uint32_t address, bool read)
{
  chip_state_t *chip = user_ctx;
  chip->first_write_byte = !read;
  return true; // ACK
}

void on_i2c_disconnect(void *user_ctx)
{
  chip_state_t *chip = user_ctx;
  chip->first_write_byte = false;
}

uint8_t on_i2c_read(void *user_ctx)
{
  chip_state_t *chip = user_ctx;
  uint8_t value = chip->regs[chip->reg_addr];
  chip->reg_addr++;
  return value;
}

bool on_i2c_write(void *user_ctx, uint8_t data)
{
  chip_state_t *chip = user_ctx;

  if (chip->first_write_byte)
  {
    chip->reg_addr = data;
    chip->first_write_byte = false;
    return true;
  }

  if (chip->reg_addr == 0xE0 && data == 0xB6)
  {
    // Soft reset
    init_registers(chip);
    update_measurement(chip);
    return true;
  }

  chip->regs[chip->reg_addr] = data;
  chip->reg_addr++;
  return true; // ACK
}

void update_timer_event(void *user_data)
{
  chip_state_t *chip = (chip_state_t *)user_data;
  update_measurement(chip);
  timer_start(chip->update_timer, 50000, true); // 50 ms
}

void chip_init(void)
{
  chip_state_t *chip = calloc(1, sizeof(chip_state_t));

  chip->temp_attr = attr_init_float("temperature", 22);
  chip->humidity_attr = attr_init_float("humidity", 20);
  chip->pressure_attr = attr_init_float("pressure", SEA_LEVEL_PRESSURE);

  init_registers(chip);
  update_measurement(chip);

  const timer_config_t timer_config = {
      .callback = update_timer_event,
      .user_data = chip,
  };
  chip->update_timer = timer_init(&timer_config);
  timer_start(chip->update_timer, 50000, true);

  const i2c_config_t i2c1 = {
      .address = BME280_BASE_ADDRESS,
      .scl = pin_init("SCL", INPUT_PULLUP),
      .sda = pin_init("SDA", INPUT_PULLUP),
      .connect = on_i2c_connect,
      .read = on_i2c_read,
      .write = on_i2c_write,
      .disconnect = on_i2c_disconnect,
      .user_data = chip,
  };
  i2c_init(&i2c1);
}
