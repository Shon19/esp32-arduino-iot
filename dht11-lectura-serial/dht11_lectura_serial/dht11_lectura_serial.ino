#include <DHT.h>

#define DHTPIN 4       
#define DHTTYPE DHT11  

DHT dht(DHTPIN, DHTTYPE);

void setup() {
  Serial.begin(9600);
  dht.begin();
}

void loop() {
  float h = dht.readHumidity();
  float t = dht.readTemperature();
  float f = dht.readTemperature(true);

  delay(2000);
  Serial.print("La humedad es: ");
  Serial.println(h);
  Serial.print("La temperatura en ºC es: ");
  Serial.println(t);
  Serial.print("La temperatura en ºF es: ");
  Serial.println(f);
}

