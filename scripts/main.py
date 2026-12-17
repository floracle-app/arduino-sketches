"""Fetch a plant from Open Plantbook and optionally add it to the Floracle backend.

Usage:
    python main.py ["scientific name"] [--post] [--api URL]

Reads the Open Plantbook token as SECRET from a .env file. Writes the full
Plantbook record to output.csv.
"""

import argparse
import csv
import os

import requests
from dotenv import load_dotenv

PLANTBOOK_URL = "https://open.plantbook.io/api/v1/plant/detail/{}"
DEFAULT_API = "http://localhost:8080"


def fetch_plant(name, token):
    response = requests.get(
        PLANTBOOK_URL.format(name), headers={"Authorization": f"Token {token}"}
    )
    response.raise_for_status()
    return response.json()


def write_csv(data, path="output.csv"):
    with open(path, "w", newline="", encoding="utf-8") as csv_file:
        writer = csv.DictWriter(csv_file, fieldnames=data.keys())
        writer.writeheader()
        writer.writerow(data)


def to_backend_plant(data):
    english = [n["name"] for n in data["common_names"] if n["language_code"] == "en"]
    return {
        "plantId": data["pid"],
        "commonName": english[0] if english else "n/a",
        "soilHumidityMax": data["max_soil_moist"],
        "soilHumidityMin": data["min_soil_moist"],
    }


def post_plant(plant, api):
    response = requests.post(f"{api}/plant/add", json=plant)
    if response.status_code == 200:
        print(response.json())
    else:
        print(f"Failed with status: {response.status_code}")


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("plant", nargs="?", default="chlorophytum comosum")
    parser.add_argument("--post", action="store_true", help="POST the plant to the backend")
    parser.add_argument("--api", default=DEFAULT_API, help=f"backend base URL (default {DEFAULT_API})")
    args = parser.parse_args()

    load_dotenv()
    data = fetch_plant(args.plant, os.getenv("SECRET"))
    for key, val in data.items():
        print(f"{key}: {val}")
    write_csv(data)

    plant = to_backend_plant(data)
    print(plant)
    if args.post:
        post_plant(plant, args.api)


if __name__ == "__main__":
    main()
