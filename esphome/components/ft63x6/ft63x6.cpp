/**************************************************************************/
/*!
  Author: Gustavo Ambrozio
  Based on work by: Atsushi Sasaki (https://github.com/aselectroworks/Arduino-FT6336U)
*/
/**************************************************************************/

#include "ft63x6.h"
#include "esphome/core/log.h"

// Registers
// Reference: https://focuslcds.com/content/FT6236.pdf

namespace esphome::ft63x6 {
static const uint8_t FT6X36_ADDR_DEVICE_MODE = 0x00;

static const uint8_t FT63X6_ADDR_TD_STATUS = 0x02;
static const uint8_t FT63X6_ADDR_TOUCH1_STATE = 0x03;
static const uint8_t FT63X6_ADDR_TOUCH1_X = 0x03;
static const uint8_t FT63X6_ADDR_TOUCH1_ID = 0x05;
static const uint8_t FT63X6_ADDR_TOUCH1_Y = 0x05;
static const uint8_t FT63X6_ADDR_TOUCH1_WEIGHT = 0x07;
static const uint8_t FT63X6_ADDR_TOUCH1_MISC = 0x08;
static const uint8_t FT6X36_ADDR_THRESHHOLD = 0x80;
static const uint8_t FT6X36_ADDR_TOUCHRATE_ACTIVE = 0x88;
static const uint8_t FT63X6_ADDR_CHIP_ID = 0xA3;

static const char *const TAG = "FT63X6";

void FT63X6Touchscreen::setup() {
  if (this->interrupt_pin_ != nullptr) {
    this->interrupt_pin_->pin_mode(gpio::FLAG_INPUT | gpio::FLAG_PULLUP);
    this->interrupt_pin_->setup();
    this->attach_interrupt_(this->interrupt_pin_, gpio::INTERRUPT_ANY_EDGE);
  }

  if (this->reset_pin_ != nullptr) {
    this->reset_pin_->setup();
    this->hard_reset_();
  }

  // Get touch resolution
  if (this->x_raw_max_ == this->x_raw_min_) {
    this->x_raw_max_ = this->display_->get_native_width();
  }
  if (this->y_raw_max_ == this->y_raw_min_) {
    this->y_raw_max_ = this->display_->get_native_height();
  }
  uint8_t chip_id = this->read_byte_(FT63X6_ADDR_CHIP_ID);
  if (chip_id != 0) {
    ESP_LOGI(TAG, "FT6336U touch driver started chipid: %d", chip_id);
  } else {
    ESP_LOGE(TAG, "FT6336U touch driver failed to start");
  }
  this->write_byte(FT6X36_ADDR_DEVICE_MODE, 0x00);
  this->write_byte(FT6X36_ADDR_THRESHHOLD, this->threshold_);
  this->write_byte(FT6X36_ADDR_TOUCHRATE_ACTIVE, 0x0E);
}

void FT63X6Touchscreen::hard_reset_() {
  if (this->reset_pin_ != nullptr) {
    this->reset_pin_->digital_write(false);
    delay(10);
    this->reset_pin_->digital_write(true);
  }
}

void FT63X6Touchscreen::dump_config() {
  ESP_LOGCONFIG(TAG, "FT63X6 Touchscreen:");
  LOG_I2C_DEVICE(this);
  LOG_PIN("  Interrupt Pin: ", this->interrupt_pin_);
  LOG_PIN("  Reset Pin: ", this->reset_pin_);
  ESP_LOGCONFIG(TAG,
                "  X Calibration: [%d, %d]\n"
                "  Y Calibration: [%d, %d]",
                this->x_raw_min_, this->x_raw_max_, this->y_raw_min_, this->y_raw_max_);
  LOG_UPDATE_INTERVAL(this);
}

void FT63X6Touchscreen::update_touches() {
  // Read the whole touch report in a single I2C transaction.
  //
  // The register layout from 0x02 (TD_STATUS) is:
  //   0x02                     : TD_STATUS (number of touch points in the low nibble)
  //   0x03..0x08               : point 1: XH, XL, YH, YL, WEIGHT, MISC
  //   0x09..0x0E               : point 2: XH, XL, YH, YL, WEIGHT, MISC
  //
  // Reading this as one burst instead of one transaction per byte matters a lot on slow
  // buses: the previous per-byte implementation issued 8 transactions for a single finger
  // (and read several registers twice), which cost ~17ms per poll on a 20kHz bus and
  // starved the render loop while a finger was held down.
  static constexpr uint8_t TD_STATUS_REG = 0x02;
  static constexpr uint8_t POINT_BYTES = 6;
  static constexpr uint8_t MAX_POINTS = 2;  // FT6236/FT6336 report at most 2 points

  uint8_t report[1 + MAX_POINTS * POINT_BYTES] = {0};
  if (!this->read_bytes(TD_STATUS_REG, report, sizeof(report))) {
    ESP_LOGW(TAG, "Failed to read touch report");
    return;
  }

  uint8_t touches = report[0] & 0x0F;
  ESP_LOGV(TAG, "Touches found: %d", touches);
  if (touches == 0x00) {
    // ESP_LOGD(TAG, "No touches detected");
    return;
  }
  if (touches > MAX_POINTS)
    touches = MAX_POINTS;

  for (uint8_t point = 0; point < touches; point++) {
    const uint8_t *p = &report[1 + point * POINT_BYTES];
    // XH holds the 2-bit event flag in bits 7..6; bit 0 of that flag is set for
    // lift-up/no-event, so only act on the remaining states.
    if (((p[0] >> 6) & 0x01) != 0)
      continue;
    uint16_t touch_id = p[2] >> 4;                    // YH holds the touch id in bits 7..4
    uint16_t x = ((p[0] & 0x0F) << 8) | p[1];         // XH low nibble + XL
    uint16_t y = ((p[2] & 0x0F) << 8) | p[3];         // YH low nibble + YL
    uint8_t weight = p[4];                            // WEIGHT
    if ((x == 0) && (y == 0)) {
      ESP_LOGW(TAG, "Reporting a (0,0) touch on %d", touch_id);
    }
    this->add_raw_touch_position_(touch_id, x, y, weight);
  }
}

uint8_t FT63X6Touchscreen::read_byte_(uint8_t addr) {
  uint8_t byte = 0;
  this->read_byte(addr, &byte);
  return byte;
}

}  // namespace esphome::ft63x6
