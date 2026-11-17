package org.wwhdrecomp.app;

import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.BatteryManager;
import android.os.SystemClock;

import java.io.BufferedReader;
import java.io.FileReader;
import java.util.ArrayList;
import java.util.List;

/**
 * Numbers for the performance overlay. Android lets apps read little of the system's state: the
 * whole-system CPU load (/proc/stat) is hidden, so CPU is this app's share of all cores
 * (/proc/self/stat); GPU load is the GPU driver's busy counter (Adreno kgsl, Mali, MediaTek GED)
 * where readable;
 * temperatures come from the thermal zones whose names say cpu / gpu, and the battery from the
 * system's battery broadcast. Anything not readable on a device shows as "–".
 */
final class PerfStats {
    float gameFps, frameMs, frameMaxMs, shownFps, fgGpuMs;
    // live: rendering resolution scale in effect, the 3D view's size, dynamic resolution's minimum
    // (0 = off) and the GPU busy share it measured (-1 = off)
    float resScale = 1, resW = 1280, resH = 720, dynMin, dynBusy = -1;
    float avgFps = Float.NaN;  // since the overlay was switched on
    private float frames0 = -1, sec0;
    float cpuPercent = -1, gpuPercent = -1;
    float cpuTemp = Float.NaN, gpuTemp = Float.NaN, batteryTemp = Float.NaN;

    private final Context context;
    private final int cores = Runtime.getRuntime().availableProcessors();
    private final long ticksPerSec = 100;  // USER_HZ, 100 on Android
    private long lastCpuTicks = -1, lastWallMs;
    private List<String> cpuZones, gpuZones;

    PerfStats(Context context) { this.context = context; }

    /** the SoC's model as the system reports it (e.g. "QTI SM8150"), else the board name */
    static String socName() {
        String m = android.os.Build.VERSION.SDK_INT >= 31 ? android.os.Build.SOC_MODEL : "";
        if (m == null || m.isEmpty() || m.equals(android.os.Build.UNKNOWN)) return android.os.Build.BOARD;
        String maker = android.os.Build.SOC_MANUFACTURER;
        return maker == null || maker.isEmpty() || maker.equals(android.os.Build.UNKNOWN) ? m : maker + " " + m;
    }

    private static String gpu = "";
    /** the GPU's name without the trademark sign, "" until the renderer has started */
    static String gpuName() {
        if (gpu.isEmpty()) gpu = Native.gpuName().replace(" (TM)", "").replace("(TM)", "").trim();
        return gpu;
    }

    /** the average starts again with the next numbers */
    void resetAverage() {
        frames0 = -1;
        avgFps = Float.NaN;
    }

    void update() { update(ControlsView.PERF_ALL); }

    void update(int itemsMask) {
        float[] n = Native.perfStats();
        gameFps = n[0];
        frameMs = n[1];
        frameMaxMs = n[2];
        shownFps = n[3];
        fgGpuMs = n[4];
        if (n.length >= 12) {
            resScale = n[7];
            resW = n[8];
            resH = n[9];
            dynMin = n[10];
            dynBusy = n[11];
        }
        if (frames0 < 0) {
            frames0 = n[5];
            sec0 = n[6];
        } else if (n[6] - sec0 >= 1) {
            avgFps = (n[5] - frames0) / (n[6] - sec0);
        }
        if ((itemsMask & ControlsView.PERF_CPU) != 0) readCpu();
        if ((itemsMask & ControlsView.PERF_GPU) != 0) readGpu();
        if ((itemsMask & (ControlsView.PERF_TEMP_CPU | ControlsView.PERF_TEMP_GPU)) != 0) {
            if (cpuZones == null) findZones();
            if ((itemsMask & ControlsView.PERF_TEMP_CPU) != 0) cpuTemp = maxTemp(cpuZones);
            if ((itemsMask & ControlsView.PERF_TEMP_GPU) != 0) gpuTemp = maxTemp(gpuZones);
        }
        if ((itemsMask & ControlsView.PERF_TEMP_BAT) != 0) readBattery();
    }

    // this process's CPU time (all threads) per wall time and core
    private void readCpu() {
        String s = readLine("/proc/self/stat");
        if (s == null) return;
        // fields after the command name in parentheses: utime and stime are the 12th and 13th
        String[] f = s.substring(s.lastIndexOf(')') + 2).split(" ");
        if (f.length < 13) return;
        try {
            long ticks = Long.parseLong(f[11]) + Long.parseLong(f[12]);
            long now = SystemClock.elapsedRealtime();
            if (lastCpuTicks >= 0 && now > lastWallMs)
                cpuPercent = 100f * (ticks - lastCpuTicks) * 1000f / ticksPerSec / (now - lastWallMs) / cores;
            lastCpuTicks = ticks;
            lastWallMs = now;
        } catch (NumberFormatException ignored) {
        }
    }

    // GPU load files: Adreno's "busy total" counter, else the first number of a percentage file
    // (Mali: utilization of the kernel driver, MediaTek GED, Exynos). The first readable one is used.
    private static final String KGSL = "/sys/class/kgsl/kgsl-3d0/gpubusy";
    private static final String[] PERCENT_FILES = {
        "/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage",
        "/sys/kernel/ged/hal/gpu_utilization",
        "/sys/class/misc/mali0/device/utilization",
        "/sys/kernel/gpu/gpu_busy",
        "/sys/class/devfreq/gpufreq/device/utilization",
    };
    private static final java.util.regex.Pattern NUMBER = java.util.regex.Pattern.compile("\\d+(\\.\\d+)?");
    private String gpuFile;  // chosen source; "" if none is readable

    private void readGpu() {
        if (gpuFile == null) {
            gpuFile = "";
            if (readLine(KGSL) != null) gpuFile = KGSL;
            else for (String p : PERCENT_FILES)
                if (!Float.isNaN(firstNumber(readLine(p)))) { gpuFile = p; break; }
        }
        if (gpuFile.isEmpty()) return;
        String s = readLine(gpuFile);
        if (s == null) return;
        if (gpuFile.equals(KGSL)) {
            String[] f = s.trim().split("\\s+");
            if (f.length < 2) return;
            try {
                long busy = Long.parseLong(f[0]), total = Long.parseLong(f[1]);
                if (total > 0) gpuPercent = 100f * busy / total;
            } catch (NumberFormatException ignored) {
            }
        } else {
            float v = firstNumber(s);
            if (v >= 0 && v <= 100) gpuPercent = v;
        }
    }

    private static float firstNumber(String s) {
        if (s == null) return Float.NaN;
        java.util.regex.Matcher m = NUMBER.matcher(s);
        if (!m.find()) return Float.NaN;
        try {
            return Float.parseFloat(m.group());
        } catch (NumberFormatException e) {
            return Float.NaN;
        }
    }

    private void findZones() {
        cpuZones = new ArrayList<>();
        gpuZones = new ArrayList<>();
        for (int i = 0; i < 128; i++) {
            String type = readLine("/sys/class/thermal/thermal_zone" + i + "/type");
            if (type == null) {
                if (i > 0 && readLine("/sys/class/thermal/thermal_zone" + (i + 1) + "/type") == null) break;
                continue;
            }
            String t = type.trim().toLowerCase();
            String path = "/sys/class/thermal/thermal_zone" + i + "/temp";
            if (t.startsWith("cpu") || t.contains("cpu-") || t.startsWith("cpuss") || t.contains("cluster")) cpuZones.add(path);
            else if (t.startsWith("gpu") || t.contains("gpuss") || t.contains("mali") || t.contains("g3d")) gpuZones.add(path);
        }
    }

    // hottest sensor of a group, °C (zones report millidegrees, a few report degrees)
    private static float maxTemp(List<String> zones) {
        float max = Float.NaN;
        for (String z : zones) {
            String s = readLine(z);
            if (s == null) continue;
            try {
                float v = Float.parseFloat(s.trim());
                if (Math.abs(v) > 1000) v /= 1000f;
                if (v > -30 && v < 150 && (Float.isNaN(max) || v > max)) max = v;
            } catch (NumberFormatException ignored) {
            }
        }
        return max;
    }

    private void readBattery() {
        Intent b = context.registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        if (b == null) return;
        int t = b.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, Integer.MIN_VALUE);  // tenths of °C
        if (t != Integer.MIN_VALUE) batteryTemp = t / 10f;
    }

    private static String readLine(String path) {
        try (BufferedReader r = new BufferedReader(new FileReader(path))) {
            return r.readLine();
        } catch (Exception e) {
            return null;
        }
    }

    private static volatile String[] freqPaths;

    static String cpuFreqSummary() {
        String[] paths = freqPaths;
        if (paths == null) {
            java.io.File dir = new java.io.File("/sys/devices/system/cpu/cpufreq");
            java.io.File[] list = dir.listFiles((d, name) -> name.startsWith("policy"));
            if (list == null || list.length == 0) {
                freqPaths = new String[0];
                return "n/a";
            }
            java.util.Arrays.sort(list, (a, b) -> {
                try {
                    return Integer.compare(Integer.parseInt(a.getName().substring(6)), Integer.parseInt(b.getName().substring(6)));
                } catch (Exception e) {
                    return a.getName().compareTo(b.getName());
                }
            });
            java.util.ArrayList<String> ok = new java.util.ArrayList<>(list.length);
            for (java.io.File p : list) {
                String f = p.getAbsolutePath() + "/scaling_cur_freq";
                if (readLine(f) != null) ok.add(f);
            }
            paths = ok.toArray(new String[0]);
            freqPaths = paths;
        }
        if (paths.length == 0) return "n/a";
        StringBuilder sb = new StringBuilder();
        for (String p : paths) {
            String s = readLine(p);
            if (s == null) continue;
            try {
                int mhz = Integer.parseInt(s.trim()) / 1000;
                if (sb.length() > 0) sb.append(',');
                sb.append(mhz);
            } catch (NumberFormatException ignored) {
            }
        }
        return sb.length() > 0 ? sb.append("MHz").toString() : "n/a";
    }

    private static String fmtVal(float v, String suffix) {
        return Float.isNaN(v) || v < 0 ? "-" : Math.round(v) + suffix;
    }

    String verboseSysLine() {
        update(ControlsView.PERF_CPU | ControlsView.PERF_GPU | ControlsView.PERF_TEMP_CPU
                | ControlsView.PERF_TEMP_GPU | ControlsView.PERF_TEMP_BAT);
        return "[sys] cpu=" + fmtVal(cpuPercent, "%") + " gpu=" + fmtVal(gpuPercent, "%")
                + " temp=" + fmtVal(cpuTemp, "C") + "," + fmtVal(gpuTemp, "C") + "," + fmtVal(batteryTemp, "C")
                + " freq=" + cpuFreqSummary();
    }
}
