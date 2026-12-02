package com.xreal.pikachuxr;

import android.content.Context;
import android.hardware.Sensor;
import android.hardware.SensorManager;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;

import java.util.List;
import java.util.Locale;

/**
 * Bluetooth & Wired Gamepad Input Router with Strict 6DoF Head-Tracking Isolation.
 *
 * - Decouples gamepad sticks from the 6DoF head camera:
 *     Left Stick  -> Pikachu world-space locomotion (walk / quadruped run)
 *     Right Stick -> Pikachu character yaw / pitch rotation
 * - Filters out gamepad 6-axis motion sensors (e.g. PS5 DualSense / DualShock / Switch Pro IMU)
 *   so Android SensorManager never mistakes a controller gyroscope for phone/glasses orientation.
 */
public final class PikaGamepad {
    private static final float STICK_DEADZONE = 0.14f;

    private static volatile String sLastControllerName = "";
    private static volatile long sLastInputMs = 0L;

    private PikaGamepad() {}

    public static boolean isControllerMotionSensor(Sensor sensor) {
        if (sensor == null) return false;
        String name = (sensor.getName() != null) ? sensor.getName().toLowerCase(Locale.US) : "";
        String vendor = (sensor.getVendor() != null) ? sensor.getVendor().toLowerCase(Locale.US) : "";
        return containsControllerKeyword(name) || containsControllerKeyword(vendor);
    }

    private static boolean containsControllerKeyword(String s) {
        if (s == null || s.isEmpty()) return false;
        return s.contains("controller")
                || s.contains("gamepad")
                || s.contains("dualsense")
                || s.contains("dualshock")
                || s.contains("wireless controller")
                || s.contains("xbox")
                || s.contains("joy-con")
                || s.contains("pro controller")
                || s.contains("8bitdo")
                || s.contains("gamesir");
    }

    public static Sensor selectSafePhoneRotationSensor(SensorManager sm) {
        if (sm == null) return null;
        int[] types = new int[]{Sensor.TYPE_GAME_ROTATION_VECTOR, Sensor.TYPE_ROTATION_VECTOR};
        for (int type : types) {
            try {
                List<Sensor> list = sm.getSensorList(type);
                if (list != null) {
                    for (Sensor s : list) {
                        if (s != null && !isControllerMotionSensor(s)) {
                            return s;
                        }
                    }
                }
            } catch (Throwable ignored) {
            }
        }
        Sensor def = sm.getDefaultSensor(Sensor.TYPE_GAME_ROTATION_VECTOR);
        if (def != null && !isControllerMotionSensor(def)) return def;
        def = sm.getDefaultSensor(Sensor.TYPE_ROTATION_VECTOR);
        if (def != null && !isControllerMotionSensor(def)) return def;
        return null;
    }

    private static boolean isGamepadSource(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                || (source & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD;
    }

    private static float applyDeadzone(float v) {
        if (Math.abs(v) < STICK_DEADZONE) return 0.0f;
        float sign = Math.signum(v);
        float mag = (Math.abs(v) - STICK_DEADZONE) / (1.0f - STICK_DEADZONE);
        return sign * Math.min(1.0f, mag);
    }

    public static boolean handleGenericMotionEvent(MotionEvent event) {
        if (event == null || !PikaNative.isLoaded()) return false;
        if ((event.getSource() & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK) {
            return false;
        }
        if (event.getActionMasked() != MotionEvent.ACTION_MOVE) {
            return false;
        }

        InputDevice dev = event.getDevice();
        if (dev != null && dev.getName() != null) {
            sLastControllerName = dev.getName();
        }
        sLastInputMs = System.currentTimeMillis();

        float lx = applyDeadzone(event.getAxisValue(MotionEvent.AXIS_X));
        float lz = applyDeadzone(event.getAxisValue(MotionEvent.AXIS_Y));
        float hatX = event.getAxisValue(MotionEvent.AXIS_HAT_X);
        float hatY = event.getAxisValue(MotionEvent.AXIS_HAT_Y);
        if (Math.abs(lx) < 0.01f && Math.abs(hatX) > 0.5f) {
            lx = hatX;
        }
        if (Math.abs(lz) < 0.01f && Math.abs(hatY) > 0.5f) {
            lz = hatY;
        }

        // Support both DualSense/HID (AXIS_Z / AXIS_RZ) and Xbox/XInput (AXIS_RX / AXIS_RY)
        float rxZ  = applyDeadzone(event.getAxisValue(MotionEvent.AXIS_Z));
        float rxRX = applyDeadzone(event.getAxisValue(MotionEvent.AXIS_RX));
        float rx   = (Math.abs(rxZ) >= Math.abs(rxRX)) ? rxZ : rxRX;

        float ryRZ = applyDeadzone(event.getAxisValue(MotionEvent.AXIS_RZ));
        float ryRY = applyDeadzone(event.getAxisValue(MotionEvent.AXIS_RY));
        float ry   = (Math.abs(ryRZ) >= Math.abs(ryRY)) ? ryRZ : ryRY;

        PikaNative.nativeSetGamepadInput(lx, lz, rx, -ry);
        return true;
    }

    public static boolean handleKeyEvent(Context ctx, KeyEvent event) {
        if (event == null || !PikaNative.isLoaded()) return false;
        int src = event.getSource();
        int keyCode = event.getKeyCode();
        if (!isGamepadSource(src) && !KeyEvent.isGamepadButton(keyCode)) {
            return false;
        }

        // Never intercept system volume or back unless it's an explicit gamepad button
        if (keyCode == KeyEvent.KEYCODE_VOLUME_UP
                || keyCode == KeyEvent.KEYCODE_VOLUME_DOWN
                || keyCode == KeyEvent.KEYCODE_VOLUME_MUTE) {
            return false;
        }

        InputDevice dev = event.getDevice();
        if (dev != null && dev.getName() != null) {
            sLastControllerName = dev.getName();
        }
        sLastInputMs = System.currentTimeMillis();

        if (event.getAction() != KeyEvent.ACTION_DOWN) {
            return KeyEvent.isGamepadButton(keyCode)
                    || keyCode == KeyEvent.KEYCODE_DPAD_LEFT
                    || keyCode == KeyEvent.KEYCODE_DPAD_RIGHT
                    || keyCode == KeyEvent.KEYCODE_DPAD_UP
                    || keyCode == KeyEvent.KEYCODE_DPAD_DOWN;
        }
        if (event.getRepeatCount() > 0) {
            return true;
        }

        Context appCtx = (ctx != null && ctx.getApplicationContext() != null) ? ctx.getApplicationContext() : ctx;
        boolean inBattle = PikaNative.nativeIsBattleActive();

        switch (keyCode) {
            case KeyEvent.KEYCODE_BUTTON_A:
            case KeyEvent.KEYCODE_DPAD_CENTER:
                if (inBattle) {
                    PikaNative.nativeUseBattleMove(0);
                } else {
                    PikaNative.nativePlayAnim(2); // 03 欢呼原地连跳
                    PikaNative.dispatchFeedback(appCtx, (1 << 8) | 2);
                }
                return true;

            case KeyEvent.KEYCODE_BUTTON_B:
                if (inBattle) {
                    PikaNative.nativeUseBattleMove(1);
                } else {
                    PikaNative.nativeTriggerUiAction(5); // 🍓 喂食物
                    PikaNative.dispatchFeedback(appCtx, (5 << 8) | 10);
                }
                return true;

            case KeyEvent.KEYCODE_BUTTON_X:
                if (inBattle) {
                    PikaNative.nativeUseBattleMove(2);
                } else {
                    PikaNative.nativePlayAnim(5); // ⚡ 十万伏特
                    PikaNative.dispatchFeedback(appCtx, (6 << 8) | 5);
                }
                return true;

            case KeyEvent.KEYCODE_BUTTON_Y:
                if (inBattle) {
                    PikaNative.nativeUseBattleMove(3);
                } else {
                    PikaNative.nativeTriggerUiAction(210); // ⚔️ 宝可梦对战开关
                }
                return true;

            case KeyEvent.KEYCODE_DPAD_LEFT:
                if (inBattle) {
                    PikaNative.nativeTriggerUiAction(214); // 切换我方宝可梦
                } else {
                    PikaNative.nativeStepAnim(-1);
                    int cur = PikaNative.nativeGetCurrentAnim();
                    PikaNative.dispatchFeedback(appCtx, (1 << 8) | cur);
                }
                return true;

            case KeyEvent.KEYCODE_DPAD_RIGHT:
                if (inBattle) {
                    PikaNative.nativeTriggerUiAction(215); // 切换对手宝可梦
                } else {
                    PikaNative.nativeStepAnim(1);
                    int cur = PikaNative.nativeGetCurrentAnim();
                    PikaNative.dispatchFeedback(appCtx, (1 << 8) | cur);
                }
                return true;

            case KeyEvent.KEYCODE_DPAD_UP:
                if (inBattle) {
                    PikaNative.nativeTriggerUiAction(212); // 再战一场
                } else {
                    PikaNative.nativeTriggerUiAction(6);   // 🤲 唤上掌心 / 跳下
                    PikaNative.dispatchFeedback(appCtx, (1 << 8) | 106);
                }
                return true;

            case KeyEvent.KEYCODE_DPAD_DOWN:
                if (inBattle) {
                    PikaNative.nativeTriggerUiAction(211); // 退出对战
                } else {
                    PikaNative.nativeTriggerUiAction(203); // 🎾 丢球捡回
                    PikaNative.dispatchFeedback(appCtx, (1 << 8) | 8);
                }
                return true;

            case KeyEvent.KEYCODE_BUTTON_L1:
                PikaNative.nativeAdjustScale(0.90f);
                return true;

            case KeyEvent.KEYCODE_BUTTON_R1:
                PikaNative.nativeAdjustScale(1.10f);
                return true;

            case KeyEvent.KEYCODE_BUTTON_SELECT:
            case KeyEvent.KEYCODE_BUTTON_MODE:
                PikaNative.nativeTriggerUiAction(3); // 空间宠物 <-> 眼前测试台
                PikaNative.dispatchFeedback(appCtx, (7 << 8) | 2);
                return true;

            case KeyEvent.KEYCODE_BUTTON_START:
            case KeyEvent.KEYCODE_BUTTON_THUMBR:
                PikaNative.nativeTriggerUiAction(202); // 重新抛球召唤 / 归中
                PikaNative.dispatchFeedback(appCtx, (1 << 8) | 3);
                return true;

            default:
                return false;
        }
    }

    public static String getDiagnosticSummary(Context ctx) {
        StringBuilder sb = new StringBuilder();
        try {
            int[] ids = InputDevice.getDeviceIds();
            int count = 0;
            if (ids != null) {
                for (int id : ids) {
                    InputDevice d = InputDevice.getDevice(id);
                    if (d == null) continue;
                    int src = d.getSources();
                    if ((src & InputDevice.SOURCE_GAMEPAD) != 0 || (src & InputDevice.SOURCE_JOYSTICK) != 0) {
                        count++;
                        sb.append("  Gamepad[").append(id).append("]: ").append(d.getName())
                          .append(" (vid=0x").append(Integer.toHexString(d.getVendorId()))
                          .append(", pid=0x").append(Integer.toHexString(d.getProductId()))
                          .append(", src=0x").append(Integer.toHexString(src)).append(")\n");
                    }
                }
            }
            if (count == 0) {
                sb.append("  ConnectedGamepads: 0\n");
            }
            if (!sLastControllerName.isEmpty()) {
                long agoSec = (System.currentTimeMillis() - sLastInputMs) / 1000L;
                sb.append("  LastActiveController: ").append(sLastControllerName)
                  .append(" (").append(agoSec).append("s ago)\n");
            }
            if (ctx != null) {
                SensorManager sm = (SensorManager) ctx.getSystemService(Context.SENSOR_SERVICE);
                if (sm != null) {
                    List<Sensor> rotSensors = sm.getSensorList(Sensor.TYPE_GAME_ROTATION_VECTOR);
                    if (rotSensors != null) {
                        for (Sensor s : rotSensors) {
                            if (s != null && isControllerMotionSensor(s)) {
                                sb.append("  FilteredControllerSensor: ").append(s.getName())
                                  .append(" / ").append(s.getVendor()).append(" (BLOCKED from 6DoF)\n");
                            }
                        }
                    }
                }
            }
        } catch (Throwable t) {
            sb.append("  GamepadDiagError: ").append(t.getMessage()).append('\n');
        }
        return sb.toString();
    }
}
