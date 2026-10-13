
/*

---ENTITIES---

User
Climate
Zone
Environment
Plant
Sensor

--Relationships--
User - Climate: a single user has one climate, one climate can have many users
User - Zone: a single user can have many zones, a single zone can have 1 user
Zone - Environment: A single zone can have many environments, a single environment can have 1 zone
Plant - Environment: A single plant can have can have many environments?, a single environment can have 1 plant


*/



CREATE TABLE IF NOT EXISTS soil_moisture_sensor (
    sensor_id SERIAL PRIMARY KEY,
    dry_val varchar,
    wet_val varchar
);

CREATE TABLE IF NOT EXISTS zone (
    zone_id SERIAL PRIMARY KEY,
    user_id BIGINT ,
    zone_name VARCHAR ,
    zone_soil_humidity INT,
    zone_plant_id VARCHAR
);

CREATE TABLE IF NOT EXISTS plant (
    plant_id VARCHAR PRIMARY KEY,
    common_name VARCHAR,
    soil_humidity_max INT,
    soil_humidity_min INT

);

CREATE TABLE IF NOT EXISTS zone_data (
    data_id SERIAL PRIMARY KEY,
    zone_id BIGINT,
    raw_value INT,
    converted_value INT,
    val_timestamp TIMESTAMP
);



