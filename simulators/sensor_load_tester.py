#!/usr/bin/env python3
"""
Floracle Sensor Load & Concurrency Tester
Tests high-frequency telemetry ingestion from Katie's ESP32 nodes into the backend and Supabase.
Uses standard Python library (no pip dependencies required).
"""

import json
import time
import urllib.request
import urllib.error
import random
import sys
from concurrent.futures import ThreadPoolExecutor

DEFAULT_API_URL = "http://localhost:8080"

VESSEL_SENSORS = [
    "E8:F6:0A:D5:13:44", # Main test pot MAC
    "70:4B:CA:4D:D8:C0",
    "00:00:00:00:00:00"
]

ZONE_SENSORS = [
    "00:00:00:00:00:00",
    "AA:BB:CC:DD:EE:01",
    "AA:BB:CC:DD:EE:02"
]

def generate_vessel_payload(sensor_id=None):
    raw_moisture = random.randint(300, 1015)
    moisture_percent = int(max(0, min(100, (raw_moisture - 300) / 7.2)))
    return {
        "sensorId": sensor_id or random.choice(VESSEL_SENSORS),
        "soilTemperature": round(random.uniform(20.0, 30.0), 2),
        "rawMoisture": raw_moisture,
        "moisturePercent": moisture_percent
    }

def generate_zone_payload(sensor_id=None):
    return {
        "sensorId": sensor_id or random.choice(ZONE_SENSORS),
        "ambientTemperature": round(random.uniform(18.0, 32.0), 2),
        "ambientHumidity": round(random.uniform(35.0, 75.0), 2),
        "lux": round(random.uniform(500.0, 25000.0), 2)
    }

def post_telemetry(endpoint, payload):
    data = json.dumps(payload).encode('utf-8')
    req = urllib.request.Request(endpoint, data=data, headers={'Content-Type': 'application/json'})
    start = time.perf_counter()
    try:
        with urllib.request.urlopen(req, timeout=5) as response:
            latency = (time.perf_counter() - start) * 1000
            return response.status, latency, None
    except urllib.error.HTTPError as e:
        latency = (time.perf_counter() - start) * 1000
        return e.code, latency, str(e)
    except Exception as e:
        latency = (time.perf_counter() - start) * 1000
        return 0, latency, str(e)

def run_stress_test(base_url, total_requests=30, concurrency=5):
    print("=" * 60)
    print(f"Floracle Sensor Ingestion Stress Test")
    print(f"Target Base URL: {base_url}")
    print(f"Total Requests: {total_requests} (50% Soil, 50% Ambient)")
    print(f"Concurrency Level: {concurrency} threads")
    print("=" * 60)

    vessel_endpoint = f"{base_url}/api/vessels/update"
    zone_endpoint = f"{base_url}/api/zones/update"

    tasks = []
    for i in range(total_requests):
        if i % 2 == 0:
            tasks.append((vessel_endpoint, generate_vessel_payload()))
        else:
            tasks.append((zone_endpoint, generate_zone_payload()))

    success_count = 0
    failure_count = 0
    latencies = []

    start_total = time.perf_counter()
    with ThreadPoolExecutor(max_workers=concurrency) as executor:
        futures = [executor.submit(post_telemetry, endpoint, payload) for endpoint, payload in tasks]
        for f in futures:
            status, latency, err = f.result()
            latencies.append(latency)
            if status in [200, 201]:
                success_count += 1
            else:
                failure_count += 1

    total_time = time.perf_counter() - start_total

    avg_latency = sum(latencies) / len(latencies) if latencies else 0
    min_latency = min(latencies) if latencies else 0
    max_latency = max(latencies) if latencies else 0
    throughput = total_requests / total_time if total_time > 0 else 0

    print("\n--- TEST RESULTS ---")
    print(f"Successful Requests : {success_count}/{total_requests} ({success_count/total_requests*100:.1f}%)")
    print(f"Failed Requests     : {failure_count}")
    print(f"Total Time Taken    : {total_time:.2f} seconds")
    print(f"Throughput          : {throughput:.1f} requests/sec")
    print(f"Latency (Min/Avg/Max): {min_latency:.1f}ms / {avg_latency:.1f}ms / {max_latency:.1f}ms")
    print("=" * 60)

if __name__ == '__main__':
    url = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_API_URL
    run_stress_test(url, total_requests=20, concurrency=4)
