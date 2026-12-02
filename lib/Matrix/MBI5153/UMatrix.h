#pragma once

#include <Arduino.h>
#include "UMatrixSettings.hpp"
#include "GFX_Layer.hpp"
#include "Matrix.h"

#include <driver/gpio.h>
#include <esp_log.h>
#include <esp_task_wdt.h>
#include "driver/gpio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lcd_dma_parallel16.hpp"
#include <array>

#include "sdkconfig.h"
#include "spi_dma_seg_tx_loop.h"

#include <iostream>

class UMatrix : public Matrix {
 private:
  bool initialized = false;
  // D<A Data to send
  Bus_Parallel16 dma_bus;

  ESP32_GREY_DMA_STORAGE_TYPE* dma_grey_gpio_data;
  // Scratch buffer for MBI commands and Vsync, so they never touch the frame.
  ESP32_GREY_DMA_STORAGE_TYPE* dma_cmd_data;
  volatile bool config_refresh_pending = false;
  // Brightness is split between the driver's output current gain (config
  // register 1, bits 0-5) and a PWM scale. See setBrightness().
  volatile uint8_t current_gain = brightness_base;
  volatile uint16_t pwm_scale = 256;  // 0..256, multiplies the 14-bit codes
  // White-balance trim at gain 0 (R, G, B), easing to 1.0 at wb_full_gain.
  // These LEDs drift green at low current; green 0.56 was tuned by eye on an
  // Upcycled panel at gain 1.
  float wb_trim0[3] = {1.0f, 0.56f, 1.0f};
  uint8_t wb_full_gain = 40;

  // Drawing writes 8-bit RGB here in MBI column order (two leading offset
  // columns). update() packs it into dma_grey_gpio_data in one pass.
  struct Rgb8 {
    uint8_t r, g, b;
  };
  Rgb8 (*framebuffer)[PANEL_MBI_RES_X] = nullptr;
  size_t framebuffer_size = 0;

  size_t dma_grey_buffer_parallel_bit_length;  // Length in bits of the buffer
                                               // -> sequance of 13 x 16 bits (2
                                               // bytes) sent in parallel =
                                               // length value of 13
  size_t dma_grey_buffer_size;  // length of buffer in memory used -> sequance
                                // of 13 x 16 bits (2 bytes) sent in parallel =
                                // value of 26 bytes

  void transform(int16_t &x, int16_t &y, int16_t &w, int16_t &h);
  void mbi_update_frame();
  void flushFramebuffer();
  void mbi_set_pixel(uint8_t x, uint8_t y,  uint8_t _r_data, uint8_t _g_data, uint8_t _b_data);
  void mbi_pre_active_dma();
  void mbi_v_sync_dma();
  void mbi_soft_reset_dma();
  void mbi_set_config_dma(unsigned int& dma_output_pos, uint16_t config_reg,
                          bool latch, bool reg2);
  void mbi_send_config_reg1_dma();
  void mbi_send_config_reg2_dma();
  void updateRegisters();

 public:
  UMatrix();

  void init() override;

  void drawPixelRGB888(uint16_t x, uint16_t y, uint8_t r_data, uint8_t g_data,
                     uint8_t b_data) override;

  void setBrightness(uint8_t newBrightness) override;
  uint8_t getBrightness() const override;
  uint8_t getXResolution() override;
  uint8_t getYResolution() override;
  
  void setRotation(uint8_t newRotation) override;
  void rotate90() override;
  void clearScreen() override;

  void update() override;
  void refreshMatrixConfig();
  uint8_t getCurrentGain() const override { return current_gain; }
  void setWhiteBalanceTrim(float r, float g, float b, uint8_t fullGain) override;
  void getWhiteBalanceTrim(float& r, float& g, float& b, uint8_t& fullGain) const override;


};