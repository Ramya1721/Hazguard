#include <WiFi.h>
#include <PubSubClient.h>
#include <DHT.h>

/* ========= WIFI ========= */
const char* ssid = "Ramya";
const char* password = "ramya@17";

/* ========= MQTT ========= */
const char* mqttServer = "test.mosquitto.org";
const int mqttPort = 1883;

/* ========= PINS ========= */
#define SOUND_PIN   34
#define MQ7_PIN     35
#define MQ135_PIN   32

#define FLAME_PIN     25
#define VIBRATION_PIN 26
#define PIR_PIN       27
#define IR_BLACK_PIN  33

#define SAFETY_RELAY    5
#define CONVEYOR_RELAY  18
#define BUZZER_PIN      23

#define DHTPIN   14
#define DHTTYPE  DHT11
DHT dht(DHTPIN, DHTTYPE);

/* ========= MQTT OBJECT ========= */
WiFiClient espClient;
PubSubClient client(espClient);

/* ========= SYSTEM STATE ========= */
enum State { NORMAL, CONVEYOR_STOP, CRITICAL, EMERGENCY };
volatile State systemState = NORMAL;

/* ========= SENSOR VALUES ========= */
volatile int soundVal = 0, mq7Val = 0, mq135Val = 0;
volatile int flameVal = HIGH, vibrationVal = LOW, pirVal = LOW, irBlackVal = HIGH;
volatile float temp = 0, hum = 0;

/* ========= BUZZER CONTROL ========= */
unsigned long lastBeep = 0;
bool buzzerState = false;

/* ========= WIFI CONNECT ========= */
void connectWiFi() {
  WiFi.begin(ssid, password);
  Serial.print("Connecting to WiFi");

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println("\nWiFi Connected");
}

/* ========= MQTT CONNECT ========= */
void connectMQTT() {
  client.setServer(mqttServer, mqttPort);

  while (!client.connected()) {
    Serial.print("Connecting to MQTT...");
    if (client.connect("HazGuardESP32")) {
      Serial.println("Connected");
    } else {
      Serial.print("Failed, rc=");
      Serial.println(client.state());
      delay(2000);
    }
  }
}

/* ========= SENSOR TASK ========= */
void SensorTask(void *pv) {
  for (;;) {

    soundVal = analogRead(SOUND_PIN);
    mq7Val   = analogRead(MQ7_PIN);
    mq135Val = analogRead(MQ135_PIN);

    flameVal     = digitalRead(FLAME_PIN);
    vibrationVal = digitalRead(VIBRATION_PIN);
    pirVal       = digitalRead(PIR_PIN);
    irBlackVal   = digitalRead(IR_BLACK_PIN);

    float t = dht.readTemperature();
    float h = dht.readHumidity();

    if (!isnan(t)) temp = t;
    if (!isnan(h)) hum = h;

    vTaskDelay(1000 / portTICK_PERIOD_MS);
  }
}

/* ========= LOGIC TASK ========= */
/* Priority: NORMAL < CRITICAL < EMERGENCY */
void LogicTask(void *pv) {
  for (;;) {

    bool flameDetected = (flameVal == LOW);

    // 1️⃣ Highest → EMERGENCY
    if (mq7Val > 2000 || mq135Val > 2000 ||
        soundVal > 1800 ||
        vibrationVal == HIGH ||
        pirVal == HIGH) {

      systemState = EMERGENCY;
    }

    // 2️⃣ Medium → CRITICAL
    else if (flameDetected ||
             temp > 60 ||
             mq7Val > 3000 ||
             mq135Val > 3000) {

      systemState = CRITICAL;
    }

    // 3️⃣ Conveyor stop
    else if (irBlackVal == LOW) {

      systemState = CONVEYOR_STOP;
    }

    // 4️⃣ Safe
    else {
      systemState = NORMAL;
    }

    vTaskDelay(300 / portTICK_PERIOD_MS);
  }
}

/* ========= ACTUATOR TASK ========= */
void ActuatorTask(void *pv) {
  for (;;) {

    unsigned long now = millis();

    switch (systemState) {

      case NORMAL:
        digitalWrite(CONVEYOR_RELAY, HIGH);
        digitalWrite(SAFETY_RELAY, LOW);
        digitalWrite(BUZZER_PIN, LOW);
        break;

      case CONVEYOR_STOP:
        digitalWrite(CONVEYOR_RELAY, LOW);
        digitalWrite(SAFETY_RELAY, LOW);
        digitalWrite(BUZZER_PIN, LOW);
        break;

      case CRITICAL:
        digitalWrite(CONVEYOR_RELAY, LOW);
        digitalWrite(SAFETY_RELAY, HIGH);

        if (now - lastBeep > 800) {
          buzzerState = !buzzerState;
          digitalWrite(BUZZER_PIN, buzzerState);
          lastBeep = now;
        }
        break;

      case EMERGENCY:
        digitalWrite(CONVEYOR_RELAY, LOW);
        digitalWrite(SAFETY_RELAY, HIGH);

        if (now - lastBeep > 300) {
          buzzerState = !buzzerState;
          digitalWrite(BUZZER_PIN, buzzerState);
          lastBeep = now;
        }
        break;
    }

    vTaskDelay(50 / portTICK_PERIOD_MS);
  }
}

/* ========= MQTT TASK ========= */
void MQTTTask(void *pv) {
  for (;;) {

    if (!client.connected()) {
      connectMQTT();
    }

    client.loop();

    String stateStr =
      systemState == NORMAL ? "NORMAL" :
      systemState == CONVEYOR_STOP ? "CONVEYOR_STOP" :
      systemState == CRITICAL ? "CRITICAL" : "EMERGENCY";

    String payload = "{";
    payload += "\"sound\":" + String(soundVal) + ",";
    payload += "\"gas\":" + String(mq7Val) + ",";
    payload += "\"air\":" + String(mq135Val) + ",";
    payload += "\"temp\":" + String(temp) + ",";
    payload += "\"humidity\":" + String(hum) + ",";
    payload += "\"vibration\":" + String(vibrationVal) + ",";
    payload += "\"pir\":" + String(pirVal) + ",";
    payload += "\"flame\":" + String(flameVal == LOW ? 1 : 0) + ",";
    payload += "\"state\":\"" + stateStr + "\"";
    payload += "}";

    client.publish("hazguard/sensors", payload.c_str());

    vTaskDelay(2000 / portTICK_PERIOD_MS);
  }
}

/* ========= SERIAL TASK ========= */
void SerialTask(void *pv) {
  for (;;) {

    Serial.println("\n========= HAZGUARD STATUS =========");

    Serial.print("Sound Value: "); Serial.println(soundVal);
    Serial.print("MQ7 Gas Value: "); Serial.println(mq7Val);
    Serial.print("MQ135 Air Quality: "); Serial.println(mq135Val);
    Serial.print("Temperature: "); Serial.print(temp); Serial.println(" °C");
    Serial.print("Humidity: "); Serial.print(hum); Serial.println(" %");

    Serial.print("System State: ");
    Serial.println(
      systemState == NORMAL ? "NORMAL" :
      systemState == CONVEYOR_STOP ? "CONVEYOR_STOP" :
      systemState == CRITICAL ? "CRITICAL" : "EMERGENCY"
    );

    Serial.println("====================================");

    vTaskDelay(3000 / portTICK_PERIOD_MS);
  }
}

/* ========= SETUP ========= */
void setup() {

  Serial.begin(115200);
  delay(1000);

  pinMode(FLAME_PIN, INPUT_PULLUP);
  pinMode(VIBRATION_PIN, INPUT);
  pinMode(PIR_PIN, INPUT);
  pinMode(IR_BLACK_PIN, INPUT_PULLUP);

  pinMode(SAFETY_RELAY, OUTPUT);
  pinMode(CONVEYOR_RELAY, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);

  dht.begin();

  connectWiFi();
  connectMQTT();

  xTaskCreate(SensorTask, "Sensor", 4096, NULL, 3, NULL);
  xTaskCreate(LogicTask, "Logic", 4096, NULL, 2, NULL);
  xTaskCreate(ActuatorTask, "Actuator", 4096, NULL, 2, NULL);
  xTaskCreate(MQTTTask, "MQTT", 4096, NULL, 1, NULL);
  xTaskCreate(SerialTask, "Serial", 4096, NULL, 1, NULL);
}

void loop() {}