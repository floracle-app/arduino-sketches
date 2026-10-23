import { useEffect, useRef, useState } from "react";
import {
  ActivityIndicator,
  Pressable,
  StyleSheet,
  Text,
  TextInput,
  View,
} from "react-native";
import type { Device, Subscription } from "react-native-ble-plx";
import { SafeAreaView } from "react-native-safe-area-context";
import {
  connect,
  requestPermissions,
  scanForDevice,
  sendDisconnectWifi,
  sendWifiCredentials,
  stopScan,
  watchStatus,
} from "../ble";

type Phase = "idle" | "scanning" | "connected";

export default function Index() {
  const [phase, setPhase] = useState<Phase>("idle");
  const [device, setDevice] = useState<Device | null>(null);
  const [ssid, setSsid] = useState("");
  const [showPassword, setShowPassword] = useState(false);
  const [username, setUsername] = useState("");
  const [password, setPassword] = useState("");
  const [status, setStatus] = useState("");
  const [error, setError] = useState("");
  const sub = useRef<Subscription | null>(null);

  useEffect(
    () => () => {
      stopScan();
      sub.current?.remove();
    },
    [],
  );

  const scan = async () => {
    setError("");
    if (!(await requestPermissions())) {
      setError("Bluetooth permissions denied.");
      return;
    }
    setPhase("scanning");
    scanForDevice(
      async (found) => {
        try {
          const d = await connect(found);
          d.onDisconnected(() => {
            sub.current?.remove();
            setDevice(null);
            setStatus("");
            setPhase("idle");
          });
          sub.current = watchStatus(d, setStatus);
          setDevice(d);
          setPhase("connected");
        } catch (e) {
          setError(String(e));
          setPhase("idle");
        }
      },
      (message) => {
        setError(message);
        setPhase("idle");
      },
    );
  };

  const cancelScan = () => {
    stopScan();
    setPhase("idle");
  };

  const send = async () => {
    if (!device) return;
    setError("");
    try {
      await sendWifiCredentials(device, ssid.trim(), password, username.trim());
    } catch (e) {
      setError(String(e));
    }
  };

  const busy = status === "connecting";

  return (
    <SafeAreaView style={styles.screen}>
      <Text style={styles.title}>Floracle BLE setup</Text>

      {phase === "idle" && <Button label="Scan for sensor" onPress={scan} />}

      {phase === "scanning" && (
        <>
          <ActivityIndicator color={GOLD} />
          <Text style={styles.note}>Looking for the sensor...</Text>
          <Button label="Cancel" onPress={cancelScan} secondary />
        </>
      )}

      {phase === "connected" && device && (
        <>
          <Text style={styles.note}>
            Connected to {device.name ?? device.id}
          </Text>
          <Text style={styles.label}>Wi-Fi network</Text>
          <TextInput
            style={styles.input}
            value={ssid}
            onChangeText={setSsid}
            autoCapitalize="none"
            autoCorrect={false}
            placeholder="SSID"
            placeholderTextColor={MUTED}
          />
          <Text style={styles.label}>Username (enterprise networks only)</Text>
          <TextInput
            style={styles.input}
            value={username}
            onChangeText={setUsername}
            autoCapitalize="none"
            autoCorrect={false}
            placeholder="Leave blank for home Wi-Fi"
            placeholderTextColor={MUTED}
          />
          <View style={styles.labelRow}>
            <Text style={styles.label}>Password</Text>
            <Pressable
              onPress={() => setShowPassword((s) => !s)}
              accessibilityRole="button"
              hitSlop={8}
            >
              <Text style={styles.toggle}>
                {showPassword ? "Hide password" : "Show password"}
              </Text>
            </Pressable>
          </View>
          <TextInput
            style={styles.input}
            value={password}
            onChangeText={setPassword}
            secureTextEntry={!showPassword}
            autoCapitalize="none"
            autoCorrect={false}
            placeholder="Password"
            placeholderTextColor={MUTED}
          />
          <Button
            label={busy ? "Connecting..." : "Send to sensor"}
            onPress={send}
            disabled={!ssid || busy}
          />
          <Button
            label="Disconnect sensor Wi-Fi"
            onPress={() => sendDisconnectWifi(device).catch(() => {})}
            secondary
          />
          <Button
            label="Drop Bluetooth"
            onPress={() => device.cancelConnection().catch(() => {})}
            secondary
          />
        </>
      )}

      {!!status && <Text style={styles.status}>Sensor status: {status}</Text>}
      {!!error && <Text style={styles.error}>{error}</Text>}
      <View style={{ flex: 1 }} />
    </SafeAreaView>
  );
}

function Button({
  label,
  onPress,
  disabled,
  secondary,
}: {
  label: string;
  onPress: () => void;
  disabled?: boolean;
  secondary?: boolean;
}) {
  return (
    <Pressable
      onPress={onPress}
      disabled={disabled}
      accessibilityRole="button"
      style={({ pressed }) => [
        styles.button,
        secondary && styles.buttonSecondary,
        disabled && styles.buttonDisabled,
        pressed && { opacity: 0.8 },
      ]}
    >
      <Text style={[styles.buttonText, secondary && { color: INK }]}>
        {label}
      </Text>
    </Pressable>
  );
}

const BG = "#15171A";
const FIELD = "#1E2124";
const BORDER = "#3A3F44";
const INK = "#EEEDE8";
const MUTED = "#9EA3A0";
const GOLD = "#D9A94A";

const styles = StyleSheet.create({
  screen: { flex: 1, backgroundColor: BG, padding: 24, gap: 12 },
  title: { color: INK, fontSize: 24, fontWeight: "600", marginBottom: 8 },
  note: { color: MUTED, fontSize: 15 },
  label: { color: MUTED, fontSize: 14, marginTop: 8 },
  labelRow: {
    flexDirection: "row",
    justifyContent: "space-between",
    alignItems: "flex-end",
  },
  toggle: { color: GOLD, fontSize: 14 },
  input: {
    height: 52,
    backgroundColor: FIELD,
    borderWidth: 1.5,
    borderColor: BORDER,
    borderRadius: 12,
    paddingHorizontal: 16,
    fontSize: 17,
    color: INK,
  },
  button: {
    height: 52,
    borderRadius: 12,
    alignItems: "center",
    justifyContent: "center",
    backgroundColor: GOLD,
  },
  buttonSecondary: {
    backgroundColor: FIELD,
    borderWidth: 1,
    borderColor: BORDER,
  },
  buttonDisabled: { opacity: 0.4 },
  buttonText: { color: BG, fontSize: 17, fontWeight: "600" },
  status: { color: INK, fontSize: 16, marginTop: 8 },
  error: { color: "#E5736B", fontSize: 14 },
});
