import { Buffer } from "buffer";
import { PermissionsAndroid, Platform } from "react-native";
import { BleManager, Device, Subscription } from "react-native-ble-plx";

// Keep in sync with bluetooth/bluetooth.ino.
export const SERVICE_UUID = "6f1a0001-5d0c-4c1e-9a52-3c6f1b7a0001";
const SSID_UUID = "6f1a0002-5d0c-4c1e-9a52-3c6f1b7a0001";
const PASS_UUID = "6f1a0003-5d0c-4c1e-9a52-3c6f1b7a0001";
const USER_UUID = "6f1a0006-5d0c-4c1e-9a52-3c6f1b7a0001";
const COMMAND_UUID = "6f1a0004-5d0c-4c1e-9a52-3c6f1b7a0001";
const STATUS_UUID = "6f1a0005-5d0c-4c1e-9a52-3c6f1b7a0001";

const CMD_CONNECT = 1;
const CMD_DISCONNECT = 2;

export const manager = new BleManager();

const encode = (s: string) => Buffer.from(s, "utf8").toString("base64");
const decode = (b64: string | null) =>
  b64 ? Buffer.from(b64, "base64").toString("utf8") : "";

export async function requestPermissions(): Promise<boolean> {
  if (Platform.OS !== "android") return true;
  const result = await PermissionsAndroid.requestMultiple([
    PermissionsAndroid.PERMISSIONS.BLUETOOTH_SCAN,
    PermissionsAndroid.PERMISSIONS.BLUETOOTH_CONNECT,
    PermissionsAndroid.PERMISSIONS.ACCESS_FINE_LOCATION,
  ]);
  return Object.values(result).every(
    (r) => r === PermissionsAndroid.RESULTS.GRANTED,
  );
}

/** Scans for the first device advertising the provisioning service. */
export function scanForDevice(
  onFound: (device: Device) => void,
  onError: (message: string) => void,
) {
  manager.startDeviceScan([SERVICE_UUID], null, (error, device) => {
    if (error) {
      onError(error.message);
      return;
    }
    if (device) {
      manager.stopDeviceScan();
      onFound(device);
    }
  });
}

export const stopScan = () => manager.stopDeviceScan();

export async function connect(device: Device): Promise<Device> {
  // The default 23-byte MTU is too small for a long SSID or password.
  const connected = await device.connect({ requestMTU: 185 });
  return connected.discoverAllServicesAndCharacteristics();
}

export function watchStatus(
  device: Device,
  onStatus: (status: string) => void,
): Subscription {
  device
    .readCharacteristicForService(SERVICE_UUID, STATUS_UUID)
    .then((c) => onStatus(decode(c.value)))
    .catch(() => {});
  return device.monitorCharacteristicForService(
    SERVICE_UUID,
    STATUS_UUID,
    (error, c) => {
      if (!error && c) onStatus(decode(c.value));
    },
  );
}

const write = (device: Device, uuid: string, b64: string) =>
  device.writeCharacteristicWithResponseForService(SERVICE_UUID, uuid, b64);

export async function sendWifiCredentials(
  device: Device,
  ssid: string,
  password: string,
  username = "",
) {
  await write(device, SSID_UUID, encode(ssid));
  // Always written so a username from an earlier attempt is cleared.
  await write(device, USER_UUID, encode(username));
  await write(device, PASS_UUID, encode(password));
  await write(device, COMMAND_UUID, Buffer.from([CMD_CONNECT]).toString("base64"));
}

export const sendDisconnectWifi = (device: Device) =>
  write(device, COMMAND_UUID, Buffer.from([CMD_DISCONNECT]).toString("base64"));
