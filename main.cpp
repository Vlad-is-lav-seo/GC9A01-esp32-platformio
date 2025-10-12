#include <Arduino.h>
#include <TFT_eSPI.h>
#include <SPI.h>
#include "BluetoothA2DPSink.h"
#include "esp_bt.h"

// ===== Display =====
TFT_eSPI tft = TFT_eSPI();

// ===== Bluetooth A2DP =====
BluetoothA2DPSink a2dp_sink;

// ===== I2S Pins =====
#define I2S_BCLK  26
#define I2S_LRC   25
#define I2S_DOUT  22

// ===== Button Pins =====
#define VOL_UP_PIN     32
#define MUTE_PIN       33
#define VOL_DOWN_PIN   27

// ===== State =====
bool bluetoothConnected = false;
bool isMuted = false;
float currentVolume = 0.5;
float savedVolume = 0.5;
volatile bool displayUpdateNeeded = true;
int currentMode = 1; // 0=TEST, 1=BLUETOOTH, 2=EXIT

// ===== Menu System =====
bool menuVisible = false;
int currentMenuSelection = 0;
const char* menuItems[] = {
    "TEST MODE",
    "BLUETOOTH", 
    "EXIT"
};
const int menuSize = 3;

// Цвета фона для разных режимов
uint16_t modeColors[] = {
    TFT_YELLOW,     // TEST MODE
    TFT_BLUE,       // BLUETOOTH
    TFT_BLACK       // EXIT
};

String connectionStatus = "Not connected";
String currentTrackName = "No track";
String btDeviceName = "ESP32-Speaker";

const unsigned long debounceDelay = 250;

// ===== Mutexes =====
SemaphoreHandle_t xDisplayMutex;
SemaphoreHandle_t xAudioMutex;

// ===== Forward Declarations =====
void drawMenu();
void toggleMenu();
void navigateMenu(int direction);
void executeMenuItem();
void updateDisplay();
void setupBluetooth();
void stopBluetooth();
void tryGetDeviceInfo();

// ===== AVRC Metadata Callback =====
void avrc_metadata_callback(uint8_t id, const uint8_t *text) {
  if (text == nullptr) return;
  
  String metadata = String((char*)text);
  Serial.printf(">>> AVRC metadata: id=0x%x, text=%s\n", id, metadata.c_str());
  
  if (xSemaphoreTake(xDisplayMutex, portMAX_DELAY) == pdTRUE) {
    switch (id) {
      case ESP_AVRC_MD_ATTR_TITLE:
        currentTrackName = metadata;
        Serial.printf(">>> Track: %s\n", currentTrackName.c_str());
        break;
        
      case ESP_AVRC_MD_ATTR_ARTIST:
        Serial.printf(">>> Artist: %s\n", metadata.c_str());
        // Используем артиста как имя устройства
        if (bluetoothConnected && btDeviceName == "Connected") {
          btDeviceName = metadata;
          Serial.printf(">>> Using artist as device: %s\n", btDeviceName.c_str());
        }
        break;
        
      case ESP_AVRC_MD_ATTR_ALBUM:
        Serial.printf(">>> Album: %s\n", metadata.c_str());
        break;
    }
    
    displayUpdateNeeded = true;
    xSemaphoreGive(xDisplayMutex);
  }
}

// ===== Connection State Callback =====
void connection_state_changed(esp_a2d_connection_state_t state, void *ptr) {
  Serial.printf(">>> Connection state changed: %d\n", state);
  
  if (xSemaphoreTake(xDisplayMutex, portMAX_DELAY) == pdTRUE) {
    if (state == ESP_A2D_CONNECTION_STATE_CONNECTED) {
      bluetoothConnected = true;
      connectionStatus = "Connected";
      btDeviceName = "Connected";
      Serial.println(">>> Bluetooth device connected!");
      
      // Попробуем получить информацию об устройстве
      tryGetDeviceInfo();
      
    } else if (state == ESP_A2D_CONNECTION_STATE_DISCONNECTED) {
      bluetoothConnected = false;
      connectionStatus = "Not connected";
      btDeviceName = "ESP32-Speaker";
      currentTrackName = "No track";
      Serial.println(">>> Bluetooth disconnected");
    }
    
    displayUpdateNeeded = true;
    xSemaphoreGive(xDisplayMutex);
  }
}

// ===== Попытка получить информацию об устройстве =====
void tryGetDeviceInfo() {
  Serial.println("=== Trying to get device info ===");
  
  // Проверим доступные методы
  if (a2dp_sink.is_connected()) {
    Serial.println("Device is connected");
    
    // В разных версиях библиотеки могут быть разные методы
    // Попробуем безопасно проверить доступные методы
    
    // Метод 1: Попробуем получить имя через рефлексию (если доступно)
    // Это может не сработать, но попробуем
    Serial.println("Checking for device name methods...");
    
    // В текущей версии библиотеки эти методы protected, но может быть
    // другой способ получить информацию
  }
}

// ===== Audio State Callback =====
void audio_state_changed(esp_a2d_audio_state_t state, void *ptr) {
  switch (state) {
    case ESP_A2D_AUDIO_STATE_STARTED:
      Serial.println(">>> Audio: STARTED");
      break;
    case ESP_A2D_AUDIO_STATE_STOPPED:
      Serial.println(">>> Audio: STOPPED");
      break;
    default:
      Serial.printf(">>> Audio state: %d\n", state);
      break;
  }
}

// ===== Show Splash Screen =====
void showSplashScreen() {
  if (xSemaphoreTake(xDisplayMutex, portMAX_DELAY) == pdTRUE) {
    tft.fillScreen(TFT_BLACK);
    tft.setTextDatum(CC_DATUM);
    tft.setTextColor(TFT_WHITE);
    tft.setTextSize(3);
    tft.drawString("BT SPEAKER", 120, 120);

    // Простая анимация
    for (int i = 0; i < 3; i++) {
      tft.drawString(".", 180 + i * 20, 120);
      xSemaphoreGive(xDisplayMutex);
      vTaskDelay(500 / portTICK_PERIOD_MS);
      xSemaphoreTake(xDisplayMutex, portMAX_DELAY);
    }

    xSemaphoreGive(xDisplayMutex);
  }
}

// ===== Setup Bluetooth =====
void setupBluetooth() {
  Serial.println(">>> Setting up Bluetooth...");
  
  // Настройка I2S пинов
  i2s_pin_config_t pin_config = {
    .bck_io_num = I2S_BCLK,
    .ws_io_num = I2S_LRC, 
    .data_out_num = I2S_DOUT,
    .data_in_num = I2S_PIN_NO_CHANGE
  };
  a2dp_sink.set_pin_config(pin_config);

  // Настройка метаданных
  a2dp_sink.set_avrc_metadata_callback(avrc_metadata_callback);
  a2dp_sink.set_on_connection_state_changed(connection_state_changed);
  a2dp_sink.set_on_audio_state_changed(audio_state_changed);
  
  // Включение метаданных
  a2dp_sink.set_avrc_metadata_attribute_mask(ESP_AVRC_MD_ATTR_TITLE | ESP_AVRC_MD_ATTR_ARTIST | ESP_AVRC_MD_ATTR_ALBUM);

  // Запуск Bluetooth
  a2dp_sink.start("ESP32-Speaker");
  
  // Установка начальной громкости
  a2dp_sink.set_volume(64); // 50%

  bluetoothConnected = false;
  connectionStatus = "Not connected";
  btDeviceName = "ESP32-Speaker";
  currentTrackName = "No track";
  
  Serial.println(">>> Bluetooth started successfully");
  Serial.println(">>> Device name: ESP32-Speaker");
  Serial.println(">>> Waiting for connections...");
}

// ===== Stop Bluetooth =====
void stopBluetooth() {
  Serial.println(">>> Stopping Bluetooth...");
  
  a2dp_sink.end();
  
  bluetoothConnected = false;
  connectionStatus = "Bluetooth Off";
  btDeviceName = "ESP32-Speaker";
  currentTrackName = "No track";
  
  Serial.println(">>> Bluetooth stopped");
}

// ===== Draw Menu =====
void drawMenu() {
  if (xSemaphoreTake(xDisplayMutex, portMAX_DELAY) == pdTRUE) {
    tft.fillScreen(TFT_BLACK);
    
    tft.setTextSize(2);
    tft.setTextDatum(CC_DATUM);
    
    for (int i = 0; i < menuSize; i++) {
      if (i == currentMenuSelection) {
        tft.fillRect(0, 40 + i * 35, 240, 30, TFT_NAVY);
        tft.setTextColor(TFT_WHITE);
      } else {
        tft.setTextColor(TFT_SILVER);
      }
      tft.drawString(menuItems[i], 120, 55 + i * 35);
    }
    
    xSemaphoreGive(xDisplayMutex);
  }
}

// ===== Execute Menu Item =====
void executeMenuItem() {
  Serial.printf(">>> Executing menu item: %d - %s\n", currentMenuSelection, menuItems[currentMenuSelection]);
  
  if (currentMenuSelection == 2) { // EXIT
    Serial.println(">>> Exit selected - going back to main screen");
    menuVisible = false;
    displayUpdateNeeded = true;
    return;
  }
  
  if (currentMenuSelection == currentMode) {
    Serial.println(">>> Same mode selected - just hiding menu");
    menuVisible = false;
    displayUpdateNeeded = true;
    return;
  }
  
  int previousMode = currentMode;
  currentMode = currentMenuSelection;
  
  // Останавливаем предыдущий режим
  if (previousMode == 1 && currentMode != 1) {
    Serial.println(">>> Stopping Bluetooth (mode change)");
    stopBluetooth();
  }

  // Показываем заставку выбора режима
  if (xSemaphoreTake(xDisplayMutex, portMAX_DELAY) == pdTRUE) {
    tft.fillScreen(modeColors[currentMode]);
    tft.setTextColor(TFT_WHITE);
    tft.setTextSize(2);
    tft.setTextDatum(CC_DATUM);
    tft.drawString("MODE: " + String(menuItems[currentMode]), 120, 100);
    xSemaphoreGive(xDisplayMutex);
  }

  // Запускаем новый режим
  if (currentMode == 1) {
    Serial.println(">>> Starting Bluetooth mode");
    setupBluetooth();
  } else if (currentMode == 0) {
    Serial.println(">>> Starting Test mode");
    // Тестовые данные
    if (xSemaphoreTake(xDisplayMutex, portMAX_DELAY) == pdTRUE) {
      btDeviceName = "Test Device";
      connectionStatus = "Connected";
      currentTrackName = "Test Song";
      xSemaphoreGive(xDisplayMutex);
    }
  }

  // Ждём 1 секунду (заставка)
  vTaskDelay(1000 / portTICK_PERIOD_MS);

  // Скрываем меню и обновляем экран
  menuVisible = false;
  displayUpdateNeeded = true;
  
  Serial.println(">>> Mode change completed");
}

// ===== Toggle Menu Visibility =====
void toggleMenu() {
  menuVisible = !menuVisible;
  Serial.printf(">>> Menu visibility: %s\n", menuVisible ? "ON" : "OFF");
  
  if (menuVisible) {
    drawMenu();
  } else {
    displayUpdateNeeded = true;
  }
}

// ===== Navigate Menu =====
void navigateMenu(int direction) {
  if (!menuVisible) return;
  
  currentMenuSelection += direction;
  if (currentMenuSelection < 0) {
    currentMenuSelection = menuSize - 1;
  } else if (currentMenuSelection >= menuSize) {
    currentMenuSelection = 0;
  }
  
  Serial.printf(">>> Navigation to: %d - %s\n", currentMenuSelection, menuItems[currentMenuSelection]);
  drawMenu();
}

// ===== Set Volume =====
void setAudioVolume(float volume) {
  if (xSemaphoreTake(xAudioMutex, portMAX_DELAY) == pdTRUE) {
    currentVolume = volume;
    
    if (currentMode == 1) {
      int volume_level = (int)(volume * 127);
      a2dp_sink.set_volume(volume_level);
      Serial.printf(">>> Volume set to: %d/127 (%.0f%%)\n", volume_level, volume * 100);
    } else {
      Serial.printf(">>> Volume set to: %.0f%%\n", volume * 100);
    }
    
    xSemaphoreGive(xAudioMutex);
    displayUpdateNeeded = true;
  }
}

// ===== Handle Buttons =====
void handleButtons() {
  static unsigned long lastButtonTime = 0;
  unsigned long currentTime = millis();
  
  if (currentTime - lastButtonTime < debounceDelay) return;

  if (digitalRead(VOL_UP_PIN) == LOW) {
    lastButtonTime = currentTime;
    Serial.println(">>> Volume Up pressed");
    
    if (menuVisible) {
      navigateMenu(-1);
    } else {
      if (isMuted) {
        isMuted = false;
        setAudioVolume(savedVolume);
      } else {
        setAudioVolume(min(currentVolume + 0.05, 1.0));
      }
    }
    return;
  }

  if (digitalRead(VOL_DOWN_PIN) == LOW) {
    lastButtonTime = currentTime;
    Serial.println(">>> Volume Down pressed");
    
    if (menuVisible) {
      navigateMenu(1);
    } else {
      if (isMuted) {
        isMuted = false;
        setAudioVolume(savedVolume);
      } else {
        setAudioVolume(max(currentVolume - 0.05, 0.0));
      }
    }
    return;
  }

  if (digitalRead(MUTE_PIN) == LOW) {
    lastButtonTime = currentTime;
    Serial.println(">>> MUTE pressed");
    
    unsigned long pressStartTime = millis();
    
    while(digitalRead(MUTE_PIN) == LOW) {
      if (millis() - pressStartTime > 5000) break;
      vTaskDelay(50 / portTICK_PERIOD_MS);
    }
    
    unsigned long pressDuration = millis() - pressStartTime;
    Serial.printf(">>> MUTE released after %lu ms\n", pressDuration);
    
    if (menuVisible) {
      executeMenuItem();
    } else {
      if (pressDuration < 1000) {
        isMuted = !isMuted;
        if (isMuted) {
          savedVolume = currentVolume;
          setAudioVolume(0.0);
          Serial.println(">>> Muted");
        } else {
          setAudioVolume(savedVolume);
          Serial.println(">>> Unmuted");
        }
      } else {
        Serial.println(">>> Long press - showing menu");
        toggleMenu();
      }
    }
  }
}

// ===== Update Display =====
void updateDisplay() {
  if (xSemaphoreTake(xDisplayMutex, portMAX_DELAY) == pdTRUE) {
    tft.fillScreen(modeColors[currentMode]);
    tft.setTextDatum(CC_DATUM);
    
    if (currentMode == 0) { // TEST MODE
      tft.setTextColor(TFT_BLACK);
    } else {
      tft.setTextColor(TFT_WHITE);
    }
    
    // Крупный шрифт - имя устройства
    tft.setTextSize(3);
    
    String displayName = btDeviceName;
    if (displayName.length() > 12) {
      displayName = displayName.substring(0, 12) + "...";
    }
    tft.drawString(displayName, 120, 50);

    // Мелкий шрифт - статус подключения и трек
    tft.setTextSize(2);
    tft.drawString(connectionStatus, 120, 90);
    
    String displayTrack = currentTrackName;
    if (displayTrack.length() > 15) {
      displayTrack = displayTrack.substring(0, 15) + "...";
    }
    tft.drawString(displayTrack, 120, 120);

    // Громкость
    tft.setTextSize(2);
    int volPercent = int(currentVolume * 100);
    String volumeText = "VOL " + String(volPercent) + "%";
    if (isMuted) volumeText = "VOL MUTED";
    tft.drawString(volumeText, 120, 160);

    // Подсказка про меню
    tft.setTextColor((currentMode == 0) ? TFT_BLACK : TFT_YELLOW);
    tft.setTextSize(1);
    tft.drawString("Hold MUTE for Menu", 120, 200);

    xSemaphoreGive(xDisplayMutex);
  }
}

// ===== Button Task =====
void buttonTask(void *pvParameters) {
  pinMode(VOL_UP_PIN, INPUT_PULLUP);
  pinMode(MUTE_PIN, INPUT_PULLUP);
  pinMode(VOL_DOWN_PIN, INPUT_PULLUP);

  Serial.println(">>> Button task started");

  while (true) {
    handleButtons();
    vTaskDelay(100 / portTICK_PERIOD_MS);
  }
}

// ===== Display Task =====
void displayTask(void *pvParameters) {
  Serial.println(">>> Display task started");

  while (true) {
    if (displayUpdateNeeded && !menuVisible) {
      updateDisplay();
      displayUpdateNeeded = false;
    }
    vTaskDelay(200 / portTICK_PERIOD_MS);
  }
}

// ===== Setup =====
void setup() {
  Serial.begin(115200);
  Serial.println("\n=== BT SPEAKER STARTING ===");
  
  xDisplayMutex = xSemaphoreCreateMutex();
  xAudioMutex = xSemaphoreCreateMutex();

  // Initialize TFT
  tft.init();
  tft.setRotation(2);
  Serial.println(">>> Display initialized");

  // Show splash screen
  showSplashScreen();
  vTaskDelay(100 / portTICK_PERIOD_MS);

  // Запускаем Bluetooth
  setupBluetooth();

  // Запускаем задачи
  xTaskCreatePinnedToCore(buttonTask, "ButtonTask", 4096, NULL, 3, NULL, 0);
  xTaskCreatePinnedToCore(displayTask, "DisplayTask", 12288, NULL, 1, NULL, 1);
  
  Serial.println(">>> All tasks started successfully");
  Serial.println(">>> System ready");
}

void loop() {
  if (displayUpdateNeeded && !menuVisible) {
    updateDisplay();
    displayUpdateNeeded = false;
  }
  vTaskDelay(1000 / portTICK_PERIOD_MS);
}
