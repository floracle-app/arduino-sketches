import os
from dotenv import load_dotenv
import requests
import json 
import csv
load_dotenv()

key = os.getenv("SECRET")
header = {"Authorization": f"Token {key}"}

plant = "chlorophytum comosum"
#plant = "chlorophytum comosum"
#plant = "saintpaulia ionantha"

url = f"https://open.plantbook.io/api/v1/plant/detail/{plant}"

response = requests.get(url, headers=header)
print(response)
data = response.json()

#print(type(data))

with open('output.csv', 'w', newline='', encoding='utf-8') as csv_file:
    # Assume the first item's keys represent the column headers
    headers = data.keys()
    
    # Initialize the DictWriter
    writer = csv.DictWriter(csv_file, fieldnames=headers)
    
    # Write the header and rows
    writer.writeheader()

for key,val in data.items():
    print(f"{key}: {val}")


plant_name = [names['name'] for names in data["common_names"] if names['language_code'] == 'en'] 

plant_name = plant_name[0] if len(plant_name) > 0 else "n/a"

#print(plant_name)
plant = {
    "plantId": data["pid"],
    "commonName": plant_name,
    "soilHumidityMax": data['max_soil_moist'],
    "soilHumidityMin": data['min_soil_moist']

}

def postPlant(plant):
    url = 'http://localhost:8080/plant/add'
    #url = 'https://floracle-api.bewimsical.com/plant/add'
    payload = plant


    # Send the request
    response = requests.post(url, json=payload)

    # Parse response
    if response.status_code == 200:
        print(response.json())
    else:
        print(f"Failed with status: {response.status_code}")

#postPlant(plant)