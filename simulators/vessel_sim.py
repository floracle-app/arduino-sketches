
import random
import requests





def post():
    url = '<api endpoint to update vessel>'

    raw_moisture = random.randint(300, 1015)
    # Approximate moisture percentage based on raw reading scale
    moisture_percent = int(max(0, min(100, (raw_moisture - 300) / 7.2)))
    sensor_ids = [
        "00:00:00:00:00:00",
        "70:4B:CA:4D:D8:C0",
        "E8:F6:0A:D5:13:44",
    ]
    record = {
        "sensorId": random.choice(sensor_ids),
        "soilTemperature": round(random.uniform(28.0, 31.5), 4),
        "rawMoisture": raw_moisture,
        "moisturePercent": moisture_percent
    }
    payload = record


    # Send the request
    response = requests.post(url, json=payload)

    # Parse response
    if response.status_code == 200:
        print(response.json())
    else:
        print(f"Failed with status: {response.status_code}")
#throw this in a loop!
post()
