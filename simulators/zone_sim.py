
import random
import requests

temp = round(random.uniform(28.0, 31.5), 4)
humid = round(random.uniform(40.0, 60.0), 2)
lux = round(random.uniform(2000.0, 20000.0), 2)
sensor_ids = [
        "00:00:00:00:00:00",
        "70:4B:CA:4D:D8:C0",
        "E8:F6:0A:D5:13:44",
    ]
sensor = "00:00:00:00:00:00"

def post(temp, humid, lux, sensor):
    url = '<your zone endpoint>'

   
    record = {
        "sensorId": sensor,
        "ambientTemperature": round(temp + random.uniform(-2, 2), 4),
        "ambientHumidity": round(humid + random.uniform(-2, 2), 2),
        "lux": round(lux + random.uniform(-2, 2), 2)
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
post(temp, humid, lux, sensor)

