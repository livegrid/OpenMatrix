#include <fcntl.h>
#include <unistd.h>

#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "ESPHomeServer.h"

using namespace esphome_api;

class MockBackend : public ESPHomeBackend {
 public:
  ESPHomeDeviceMetadata meta;
  ESPHomeSnapshot snap;
  std::vector<std::string> effects = {"Noise", "Snake", "Flock",
                                      "Game of Life", "LSystem"};
  std::vector<std::string> images = {"Hut.gif", "Underwater.gif"};
  int demoCount = 0;

  MockBackend() {
    meta.name = "livegrid-a1b2c3";
    meta.friendlyName = "Livegrid Test";
    meta.macAddress = "AA:BB:CC:DD:EE:FF";
    meta.model = "Livegrid 78x78";
    meta.manufacturer = "Livegrid";
    meta.projectName = "Livegrid.OpenMatrix 78x78";
    meta.projectVersion = "2.4.2";
    meta.esphomeVersion = "2025.5.0";
    meta.compilationTime = "Dec 16 2026 12:00:00";
    meta.webserverPort = 80;
    meta.luxSupported = true;

    snap.power = true;
    snap.brightness = 200;
    snap.autobrightness = true;
    snap.darkAutoPower = false;
    snap.showTextOnUpdate = false;
    snap.modeName = "Aquarium";
    snap.effectName = "Noise";
    snap.imageName = "Hut.gif";
    snap.textPayload = "Hello, World!";
    snap.textSize = "Medium";
    snap.hasTemperature = true;
    snap.temperatureC = 22.5f;
    snap.hasHumidity = true;
    snap.humidityPct = 45.0f;
    snap.hasCo2 = true;
    snap.co2Ppm = 612;
    snap.hasLux = true;
    snap.lux = 145.0f;
  }

  ESPHomeDeviceMetadata getMetadata() override { return meta; }
  ESPHomeSnapshot getSnapshot() override { return snap; }
  std::vector<std::string> getEffectNames() override { return effects; }
  std::vector<std::string> getImageNames() override { return images; }

  void setLight(bool hasState, bool state, bool hasBrightness,
                uint8_t brightness, bool hasEffect,
                const std::string& effect) override {
    if (hasState) snap.power = state;
    if (hasBrightness) {
      snap.brightness = brightness;
      snap.autobrightness = false;
    }
    if (hasEffect && !effect.empty()) {
      if (effect == "Aquarium" || effect == "Image" || effect == "Text" ||
          effect == "DMX") {
        snap.modeName = effect;
      } else {
        snap.modeName = "Effect";
        snap.effectName = effect;
      }
    }
  }

  void setMode(const std::string& modeName) override {
    snap.modeName = modeName;
  }

  void setEffect(const std::string& effectName) override {
    snap.modeName = "Effect";
    snap.effectName = effectName;
  }

  void setImage(const std::string& imageName) override {
    snap.modeName = "Image";
    snap.imageName = imageName;
  }

  void setText(const std::string& text) override {
    snap.textPayload = text;
    if (snap.showTextOnUpdate) {
      snap.modeName = "Text";
    }
  }

  void setTextSize(const std::string& sizeName) override {
    snap.textSize = sizeName;
  }

  void setAutoBrightness(bool enabled) override {
    snap.autobrightness = enabled;
  }

  void setDarkAutoPower(bool enabled) override {
    snap.darkAutoPower = enabled;
  }

  void setShowTextOnUpdate(bool enabled) override {
    snap.showTextOnUpdate = enabled;
  }

  void triggerAquariumDemo() override { ++demoCount; }

  void triggerRestart() override {}

  void onClientCountChanged(size_t) override {}
};

int main(int argc, char** argv) {
  uint16_t port = 0;
  uint32_t sensorIntervalMs = 50;
  for (int i = 1; i + 1 < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--port") {
      port = static_cast<uint16_t>(std::atoi(argv[i + 1]));
    } else if (arg == "--sensor-interval-ms") {
      sensorIntervalMs = static_cast<uint32_t>(std::atoi(argv[i + 1]));
    }
  }

  int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
  if (flags >= 0) {
    fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
  }

  MockBackend backend;
  ESPHomeServer server(&backend);
  server.setStatePollIntervalMs(10);
  server.setSensorPushIntervalMs(sensorIntervalMs);

  if (!server.begin(port)) {
    std::cerr << "Failed to bind port " << port << std::endl;
    return 1;
  }

  std::cout << "READY " << server.getBoundPort() << std::endl;

  std::string lineBuf;
  bool running = true;
  while (running) {
    server.loop();

    char buf[256];
    ssize_t n = ::read(STDIN_FILENO, buf, sizeof(buf));
    if (n > 0) {
      lineBuf.append(buf, static_cast<size_t>(n));
      size_t pos;
      while ((pos = lineBuf.find('\n')) != std::string::npos) {
        std::string cmd = lineBuf.substr(0, pos);
        lineBuf.erase(0, pos + 1);
        std::istringstream iss(cmd);
        std::string verb;
        iss >> verb;
        if (verb == "quit") {
          running = false;
          break;
        } else if (verb == "sensor") {
          float t = 0.0f, h = 0.0f, l = 0.0f;
          int32_t c = 0;
          if (iss >> t >> h >> c >> l) {
            backend.snap.temperatureC = t;
            backend.snap.humidityPct = h;
            backend.snap.co2Ppm = c;
            backend.snap.lux = l;
          }
        } else if (verb == "status") {
          std::cout << "STATUS demo=" << backend.demoCount << std::endl;
        }
      }
    }
    usleep(5000);
  }

  server.stop();
  return 0;
}
