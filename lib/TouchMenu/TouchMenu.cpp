#include "TouchMenu.h"
#include "Aquarium.h"
#include "TimeService.h"
#include "ClockOverlay.h"
#include "driver/touch_sensor.h"

namespace {

bool touchBaselinesReady(const uint8_t* pins, size_t count) {
  for (size_t i = 0; i < count; i++) {
    int8_t pad = digitalPinToTouchChannel(pins[i]);
    if (pad <= 0) {
      return false;
    }
    uint32_t benchmark = 0;
    if (touch_pad_read_benchmark((touch_pad_t)pad, &benchmark) != ESP_OK) {
      return false;
    }
    // 0 and the max sample are the pre-measurement values, not a real baseline.
    if (benchmark == 0 || benchmark >= TOUCH_PAD_THRESHOLD_MAX) {
      return false;
    }
  }
  return true;
}

}  // namespace

TouchMenu* TouchMenu::instance = nullptr;

TouchMenu* TouchMenu::getInstance() { return instance; }

void TouchMenu::gotTouch1() { getInstance()->touch1detected = true; }
void TouchMenu::gotTouch2() { getInstance()->touch2detected = true; }

TouchMenu::TouchMenu(Matrix* matrix, StateManager* stateManager, WebServerManager* webServerManager, Aquarium* aquarium, long touchThreshold)
    : matrix(matrix), stateManager(stateManager), webServerManager(webServerManager), aquarium(aquarium), touchThreshold(touchThreshold) {
  instance = this;
}

std::string TouchMenu::getSensorDataMenuText() const {
  return sensorDataVisible ? "Hide SensorData" : "Show SensorData";
}

std::string TouchMenu::getTemperatureUnitText() const {
  TemperatureUnit currentUnit = stateManager->getState()->temperatureUnit;
  log_i("Getting temperature unit text. Current unit: %d", (int)currentUnit);
  return currentUnit == TemperatureUnit::CELSIUS ? "Temp> Celsius" : "Temp> Fahrenheit";
}

std::vector<std::string> TouchMenu::getItemList() const {
  std::vector<std::string> baseList = {"Go Back","WiFi Info", getSensorDataMenuText(), getTemperatureUnitText(), "Brightness", "Clock", "Start Demo", "Turn Off", "Factory Reset"};
  return baseList;
}

void TouchMenu::executeMenuItem(const std::string& selectedOption) {
  if (selectedOption == "Go Back") {
    menuOpen = false;
  } else if (selectedOption == "Show SensorData" || selectedOption == "Hide SensorData") {
    sensorDataVisible = !sensorDataVisible;
  } else if (selectedOption == "Temp> Celsius" || selectedOption == "Temp> Fahrenheit") {
    // Log current state
    log_i("Current temperature unit: %d", (int)stateManager->getState()->temperatureUnit);
    TemperatureUnit newUnit = (selectedOption == "Temp> Fahrenheit") ? TemperatureUnit::CELSIUS : TemperatureUnit::FAHRENHEIT;
    stateManager->getState()->temperatureUnit = newUnit;
    stateManager->save();
    log_i("New temperature unit set to: %d", (int)stateManager->getState()->temperatureUnit);
  } else if (selectedOption == "Start Demo") {
    menuOpen = false;
    startDemo = true;
    currentMenuItem = 0;
  } else if (selectedOption == "Turn Off") {
    menuOpen = false;
    stateManager->getState()->power = false;
    currentMenuItem = 0;
  } else if (selectedOption == "WiFi Info") {
    showWiFiInfo = true;
    currentMenuItem = 0;
  } else if (selectedOption == "Brightness") {
    showBrightnessControl = true;
    currentMenuItem = 0;
  } else if (selectedOption == "Clock") {
    showClockControl = true;
    currentMenuItem = 0;
  }
}

void TouchMenu::handleDoubleTap(uint8_t pin) {
  if (stateManager->getState()->power == false) {
    stateManager->getState()->power = true;
    return;
  }
  if(!menuOpen) {
    menuOpen = true;
  }
  log_i(" --- T%d Double Tap", pin - 10);
}

void TouchMenu::handleSingleTap(uint8_t pin) {
  if (!stateManager->getState()->power) {
    stateManager->getState()->power = true;
    stateManager->save();
    return;
  }
  if (menuOpen) {
    if (showBrightnessControl) {
      if (pin == 11) { // Use pin 11 to adjust brightness
        if (currentMenuItem == 1) { // Toggle between Auto and Manual
          stateManager->getState()->autobrightness = !stateManager->getState()->autobrightness;
          stateManager->save();
        } else if (currentMenuItem == 2 && !stateManager->getState()->autobrightness) { // Only adjust brightness if brightness control is selected and in manual mode
          int newBrightness = stateManager->getState()->brightness + 10;
          if (newBrightness > 255) newBrightness = 50; // Wrap around to 50 when it reaches over 255
          stateManager->getState()->brightness = newBrightness;
          matrix->setBrightness(newBrightness);
        } else if (currentMenuItem == 0) { // Go Back
          showBrightnessControl = false;
          currentMenuItem = 0;
        }
      } else if (pin == 13) { // Use pin 13 to scroll through the menu
        currentMenuItem = (currentMenuItem + 1) % (stateManager->getState()->autobrightness ? 2 : 3); // Toggle between Go Back, Auto/Manual, and Adjust if in manual mode
      }
      return;
    }
    if (showClockControl) {
      handleClockMenuTap(pin);
      return;
    }
    if (showWiFiInfo) {
      if (confirmationRequired) {
        if (pin == 13) {
          currentMenuItem = (currentMenuItem + 1) % 5; // Scroll through all 5 options
        } else if (pin == 11) {
          optionSelected = true;
        }
      }
      else {
        if (pin == 13) {
          currentMenuItem = (currentMenuItem + 1) % 2; // Toggle between Go Back and Reset WiFi
        } else if (pin == 11) {
          if (currentMenuItem == 0) { // Go Back
            showWiFiInfo = false;
          } else if (currentMenuItem == 1) { // Reset WiFi
            confirmationRequired = true;
            itemToConfirm = "Reset WiFi Settings?";
            currentMenuItem = 0; // Default to "No"
          }
        }
      }
      return;
    }
    
    std::vector<std::string> currentItemList = getItemList();
    if (confirmationRequired) {
      if (pin == 13) {
        currentMenuItem = (currentMenuItem + 1) % 5; // 2 options in confirmation menu
      } else if (pin == 11) {
        optionSelected = true;
      }
    } else {
      if (pin == 13) {
        currentMenuItem = (currentMenuItem + 1) % currentItemList.size();
      } else if (pin == 11) {
        if (currentItemList[currentMenuItem] == "Factory Reset") {
          confirmationRequired = true;
          itemToConfirm = currentItemList[currentMenuItem];
          currentMenuItem = 0; // Default to "No"
        } else {
          optionSelected = true;
        }
      }
    }
  } else if (pin == 11) {
    menuOpen = true;
  }
  log_i(" --- T%d Single Tap", pin == 11 ? 1 : 2);
}

void TouchMenu::displayMenu() {
  matrix->background->setFont(&Font4x5Fixed);
  matrix->background->setTextSize(1);
  matrix->background->clear();
  matrix->background->setCursor(0,5);
  
  if (showWiFiInfo) {
    if (confirmationRequired) {
      displayConfirmation("Reset WiFi?");
    } else {
      displayWiFiInfo();
    }
  } else if (showBrightnessControl) {
    displayBrightnessControl();
  } else if (showClockControl) {
    displayClockControl();
  } else if (confirmationRequired) {
    displayConfirmation("Factory Reset?");
  } else {
    std::vector<std::string> currentItemList = getItemList();
    for (size_t i = 0; i < currentItemList.size(); i++) {
      if (i == currentMenuItem) {
        matrix->background->setTextColor(activeColor);
        matrix->background->println((">" + currentItemList[i]).c_str());
      } else {
        matrix->background->setTextColor(inactiveColor);
        matrix->background->println((">" + currentItemList[i]).c_str());
      }
    }
  }

  matrix->background->display();

  if (optionSelected) {
    if (confirmationRequired) {
      if (currentMenuItem == 2) { // Yes is now the middle option
        if (itemToConfirm == "Factory Reset") {
          webServerManager->nw.reset();
          LittleFS.remove("/aquarium_state.json");
          LittleFS.remove("/state.json");
          ESP.restart();
        } else if (itemToConfirm == "Reset WiFi Settings?") {
          webServerManager->nw.reset();
          ESP.restart();
        }
      }
      confirmationRequired = false;
      itemToConfirm = "";
      showWiFiInfo = false; // Ensure we exit WiFi info after confirmation
      currentMenuItem = 0;
    } else {
      std::string selectedOption = getItemList()[currentMenuItem];
      log_i("Selected option: %s", selectedOption.c_str());
      executeMenuItem(selectedOption);
      if (selectedOption != "Go Back") {
        currentMenuItem = 0; // Reset to "Go Back" after executing any other option
      }
    }
    optionSelected = false;
  }
}

void TouchMenu::displayConfirmation(const char* message) {
  matrix->background->setTextColor(inactiveColor);
  matrix->background->println(message);
  matrix->background->println("");
  
  const char* options[] = {"No", "No", "Yes", "No", "No"};
  for (int i = 0; i < 5; i++) {
    matrix->background->setTextColor(currentMenuItem == i ? activeColor : inactiveColor);
    matrix->background->print(">");
    matrix->background->println(options[i]);
  }
}


void TouchMenu::displayWiFiInfo() {
  matrix->background->setTextColor(inactiveColor);
  matrix->background->println("WiFi Info:");
  
  // Get WiFi information from NetWizard
  NetWizard* nw = &webServerManager->nw;
  NetWizardConnectionStatus status = nw->getConnectionStatus();
  
  switch (status) {
    case NetWizardConnectionStatus::CONNECTED:
      matrix->background->setTextColor(activeColor);
      matrix->background->println("Status: Connected");
      matrix->background->println(("IP: " + nw->localIP().toString()).c_str());
      matrix->background->setTextColor(inactiveColor);
      matrix->background->println(("SSID: " + String(nw->getSSID())).c_str());
      break;
    case NetWizardConnectionStatus::DISCONNECTED:
      matrix->background->setTextColor(activeColor);
      matrix->background->println("Status: Disconnected");
      matrix->background->setTextColor(inactiveColor);
      break;
    case NetWizardConnectionStatus::CONNECTING:
      matrix->background->setTextColor(activeColor);
      matrix->background->println("Status: Connecting...");
      matrix->background->setTextColor(inactiveColor);
      break;
    default:
      matrix->background->setTextColor(activeColor);
      matrix->background->println("Status: Unknown");
      matrix->background->setTextColor(inactiveColor);
      break;
  }
  
  matrix->background->println("");
  matrix->background->setTextColor(currentMenuItem == 0 ? activeColor : inactiveColor);
  matrix->background->println(">Go Back");
  matrix->background->setTextColor(currentMenuItem == 1 ? activeColor : inactiveColor);
  matrix->background->println(">Reset WiFi");
}

void TouchMenu::displayBrightnessControl() {
  matrix->background->setTextColor(inactiveColor);
  matrix->background->println("Brightness:");
  matrix->background->println("");

  // Add Go Back option
  matrix->background->setTextColor(currentMenuItem == 0 ? activeColor : inactiveColor);
  matrix->background->print(">");
  matrix->background->println("Go Back");

  // Show either Auto or Manual based on the current state
  const char* modeOption = stateManager->getState()->autobrightness ? "Auto" : "Manual";
  matrix->background->setTextColor(currentMenuItem == 1 ? activeColor : inactiveColor);
  matrix->background->print(">");
  matrix->background->println(modeOption);

  // Show brightness adjustment only if in manual mode
  if (!stateManager->getState()->autobrightness) {
    matrix->background->setTextColor(currentMenuItem == 2 ? activeColor : inactiveColor);
    matrix->background->print(">");
    matrix->background->println("Adjust");

    int brightness = stateManager->getState()->brightness;
    matrix->background->setTextColor(activeColor);
    matrix->background->println("");
    matrix->background->println(("Current: " + String(brightness) + "/255").c_str());
  }
}

// Clock submenu: Go Back, On/Off, and once the clock is on, 24h/12h, the
// black border used over the aquarium, row vs stacked layout, digit colour,
// digit size, and (12-hour only) the AM/PM marker.
uint8_t TouchMenu::clockMenuItemCount() const {
  const auto& clock = stateManager->getState()->settings.clock;
  if (!clock.enabled) return 2;
  return clock.format24h ? 7 : 8;
}

void TouchMenu::handleClockMenuTap(uint8_t pin) {
  auto& clock = stateManager->getState()->settings.clock;
  if (pin == 13) {
    currentMenuItem = (currentMenuItem + 1) % clockMenuItemCount();
    return;
  }
  if (pin != 11) return;
  switch (currentMenuItem) {
    case 0:
      showClockControl = false;
      currentMenuItem = 0;
      return;
    case 1:
      clock.enabled = !clock.enabled;
      if (currentMenuItem >= clockMenuItemCount()) currentMenuItem = 0;
      break;
    case 2:
      clock.format24h = !clock.format24h;
      if (currentMenuItem >= clockMenuItemCount()) currentMenuItem = 0;
      break;
    case 3:
      clock.outline = !clock.outline;
      break;
    case 4:
      clock.layout = clock.layout == CLOCK_LAYOUT_STACKED ? CLOCK_LAYOUT_ROW : CLOCK_LAYOUT_STACKED;
      break;
    case 5:  // cycle palettes; Custom uses the colour picked in the web UI
      clock.color = (clock.color + 1) % CLOCK_COLOR_COUNT;
      break;
    case 6:
      clock.size = (clock.size + 1) % CLOCK_SIZE_COUNT;
      break;
    case 7:
      clock.meridiem = !clock.meridiem;
      break;
  }
  stateManager->save();
  log_i("Clock: enabled=%d 24h=%d border=%d layout=%d", clock.enabled, clock.format24h,
        clock.outline, clock.layout);
}

void TouchMenu::displayClockControl() {
  const auto& clock = stateManager->getState()->settings.clock;
  auto item = [&](uint8_t index, const char* label) {
    matrix->background->setTextColor(currentMenuItem == index ? activeColor : inactiveColor);
    matrix->background->print(">");
    matrix->background->println(label);
  };

  // Fit up to 8 items on the panel: keep the header and items, then add the
  // time/timezone status, then the spacers, as far as the height allows.
  const uint8_t count = clockMenuItemCount();
  const int maxLines = (matrix->getYResolution() + 1) / 6;  // 6 px per line
  int used = 1 + count;
  const bool showStatus = used + 2 <= maxLines;
  if (showStatus) used += 2;
  const bool topGap = used + 1 <= maxLines;
  if (topGap) used++;
  const bool statusGap = showStatus && used + 1 <= maxLines;
  matrix->background->setTextColor(inactiveColor);
  matrix->background->println("Clock:");
  if (topGap) matrix->background->println("");
  item(0, "Go Back");
  item(1, clock.enabled ? "Clock: On" : "Clock: Off");
  if (clock.enabled) {
    item(2, clock.format24h ? "24 Hour" : "12 Hour");
    item(3, clock.outline ? "Border: On" : "Border: Off");
    item(4, clock.layout == CLOCK_LAYOUT_STACKED ? "Layout: Stack" : "Layout: Row");
    static const char* const kColorNames[] = {"Color: Aurora", "Color: White", "Color: Amber",
                                              "Color: Ice", "Color: Custom"};
    item(5, kColorNames[clock.color < CLOCK_COLOR_COUNT ? clock.color : 0]);
    static const char* const kSizeNames[] = {"Size: Small", "Size: Medium", "Size: Large",
                                             "Size: XL"};
    item(6, kSizeNames[clock.size < CLOCK_SIZE_COUNT ? clock.size : CLOCK_SIZE_LARGE]);
    if (!clock.format24h) item(7, clock.meridiem ? "AM/PM: On" : "AM/PM: Off");
  }
  if (!showStatus) return;

  // Sync state and the active timezone (city part only, to fit the panel).
  TimeService& ts = TimeService::getInstance();
  if (statusGap) matrix->background->println("");
  matrix->background->setTextColor(activeColor);
  struct tm now;
  if (ts.getLocalTime(now)) {
    char buf[12];
    strftime(buf, sizeof(buf), "%H:%M:%S", &now);
    matrix->background->println(buf);
  } else {
    matrix->background->println("Syncing...");
  }
  matrix->background->setTextColor(inactiveColor);
  String zone = ts.currentTimezone();
  const int slash = zone.lastIndexOf('/');
  if (slash >= 0) zone = zone.substring(slash + 1);
  zone.replace('_', ' ');
  if (zone.length() > 12) zone = zone.substring(0, 12);
  matrix->background->println(zone.c_str());
}

void TouchMenu::setupInterrupts() {
  const uint8_t pins[2] = {11, 13};
  // A touch is (reading - benchmark) > threshold. The benchmark powers up as
  // the max sample, so arming the real threshold immediately latches the pad
  // active until a physical press forces it to update.
  touchAttachInterrupt(pins[0], gotTouch1, TOUCH_PAD_THRESHOLD_MAX);
  touchAttachInterrupt(pins[1], gotTouch2, TOUCH_PAD_THRESHOLD_MAX);

  delay(50);
  for (int attempt = 0; attempt < 5; attempt++) {
    touch_pad_reset_benchmark(TOUCH_PAD_MAX);
    delay(20);
    if (touchBaselinesReady(pins, 2)) {
      break;
    }
  }

  for (uint8_t pin : pins) {
    int8_t pad = digitalPinToTouchChannel(pin);
    if (pad < 0) {
      log_e("No touch channel on GPIO%d", pin);
      continue;
    }
    uint32_t benchmark = 0;
    touch_pad_read_benchmark((touch_pad_t)pad, &benchmark);
    touch_pad_set_thresh((touch_pad_t)pad, (uint32_t)touchThreshold);
    log_i("Touch GPIO%d benchmark=%u threshold=%u", pin, benchmark, (unsigned)touchThreshold);
  }

  touch_pad_intr_clear((touch_pad_intr_mask_t)(TOUCH_PAD_INTR_MASK_ACTIVE | TOUCH_PAD_INTR_MASK_INACTIVE));
  ignoreTouchUntil = millis() + 200;
  touch1detected = false;
  touch2detected = false;
}

void TouchMenu::update() {
  unsigned long now = millis();

  for (int i = 0; i < 2; i++) {
    bool* touchDetected = nullptr;
    uint8_t pin = 11 + i * 2; // This will give us pins 11 and 13

    switch (i) {
      case 0: touchDetected = &touch1detected; break;
      case 1: touchDetected = &touch2detected; break;
    }

    if (*touchDetected) {
      *touchDetected = false;
      if (now < ignoreTouchUntil) {
        if (pin == 13 && aquarium) {
          aquarium->onTouchReleased();
        }
        continue;
      }
      if (touchInterruptGetLastStatus(pin)) {
        log_i(" --- T%d Touched", i + 1);
        
        // Handle food functionality for pin 13 when menu is not open
        if (pin == 13 && !menuOpen && aquarium) {
          aquarium->onTouchStarted();
        } else {
          handleSingleTap(pin);
        }
        lastTapTime[i] = now;
      } else {
        log_i(" --- T%d Released", i + 1);
        
        // Handle food release for pin 13 when menu is not open
        if (pin == 13 && !menuOpen && aquarium) {
          aquarium->onTouchReleased();
        }
      }
    }
  }
}

bool TouchMenu::isMenuOpen() {
  return menuOpen;
}

bool TouchMenu::isDisplayOn() {
  return turnOff;
}

bool TouchMenu::showSensorData() {
  return sensorDataVisible;
}

bool TouchMenu::shouldStartDemo() {
  if (startDemo) {
    startDemo = false;
    return true;
  }
  return false;
}