package io.github.toomykins.fugue;

import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.Context;
import android.os.Build;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.List;

/**
 * Why did the previous process of this app end? {@link ActivityManager#getHistoricalProcessExitReasons} (Android 11 / API 30+)
 * keeps the last few exits with a reason (CRASH, CRASH_NATIVE, ANR, LOW_MEMORY, USER_REQUESTED, EXIT_SELF, SIGNALED, ...), the
 * status or signal, the importance the process had, a timestamp, the system's description and its memory use. For a native
 * crash or an ANR the system also keeps the trace (a text ANR trace, a protobuf tombstone). Native code (shell/exitinfo.h) turns
 * this into the "previous run" section of the Logs viewer and decides whether to show the "ended unexpectedly" banner.
 *
 * <p>Returns JSON so the native side has one string to parse: {"api":N,"available":bool,"error":"..","records":[{reason,
 * reasonCode,status,pid,importance,timestamp,description,pss,rss,trace,traceError}]}. A trace is capped at maxTraceBytes (maxNativeTraceBytes for a native crash) and sent
 * as ISO-8859-1 text so no byte is lost. Nothing here is secret (no account names): the native side still redacts the text.
 */
public final class FugueExitInfo {
    private FugueExitInfo() {}

    public static String read(Context context, int maxRecords, int maxTraceBytes, int maxNativeTraceBytes) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) {
            // API 28-29: nothing recorded. (The API-30 classes live in Api30 so this one loads and verifies on any device.)
            return "{\"api\":" + Build.VERSION.SDK_INT + ",\"available\":false,\"records\":[]}";
        }
        return Api30.read(context, maxRecords, maxTraceBytes, maxNativeTraceBytes);
    }

    private static final class Api30 {
    static String read(Context context, int maxRecords, int maxTraceBytes, int maxNativeTraceBytes) {
        JSONObject out = new JSONObject();
        try {
            out.put("api", Build.VERSION.SDK_INT);
            out.put("available", false);
            out.put("records", new JSONArray());
            ActivityManager am = (ActivityManager) context.getSystemService(Context.ACTIVITY_SERVICE);
            if (am == null) {
                out.put("error", "no ActivityManager");
                return out.toString();
            }
            List<ApplicationExitInfo> exits = am.getHistoricalProcessExitReasons(context.getPackageName(), 0, maxRecords);
            JSONArray records = new JSONArray();
            for (int i = 0; i < exits.size(); i++) {
                ApplicationExitInfo e = exits.get(i);
                JSONObject r = new JSONObject();
                int reason = e.getReason();
                r.put("reason", reasonName(reason));
                r.put("reasonCode", reason);
                r.put("status", e.getStatus());
                r.put("pid", e.getPid());
                r.put("importance", importanceName(e.getImportance()));
                r.put("timestamp", e.getTimestamp());
                String d = e.getDescription();
                if (d != null) r.put("description", d);
                r.put("pss", e.getPss());
                r.put("rss", e.getRss());
                // The system keeps a trace for native crashes (tombstone) and ANRs only, and only for the newest records.
                if (i < 2 && (reason == ApplicationExitInfo.REASON_CRASH_NATIVE || reason == ApplicationExitInfo.REASON_ANR)) {
                    try (InputStream in = e.getTraceInputStream()) {
                        if (in == null) {
                            r.put("traceError", "the system kept no trace for this exit");
                        } else {
                            ByteArrayOutputStream buf = new ByteArrayOutputStream();
                            byte[] chunk = new byte[8192];
                            int n;
                            // A tombstone is 100-500 KB (the native side decodes only its start); an ANR trace needs far less.
                            final int cap = reason == ApplicationExitInfo.REASON_CRASH_NATIVE ? maxNativeTraceBytes : maxTraceBytes;
                            while (buf.size() < cap && (n = in.read(chunk, 0, Math.min(chunk.length, cap - buf.size()))) > 0)
                                buf.write(chunk, 0, n);
                            r.put("trace", new String(buf.toByteArray(), StandardCharsets.ISO_8859_1));
                        }
                    } catch (Throwable t) {
                        r.put("traceError", "could not read the trace: " + t.getClass().getSimpleName());
                    }
                }
                records.put(r);
            }
            out.put("records", records);
            out.put("available", true);
        } catch (Throwable t) {
            try {
                out.put("error", t.getClass().getSimpleName() + ": " + t.getMessage());
            } catch (Throwable ignored) {
            }
        }
        return out.toString();
    }

    private static String reasonName(int reason) {
        switch (reason) {
            case ApplicationExitInfo.REASON_ANR: return "ANR";
            case ApplicationExitInfo.REASON_CRASH: return "CRASH";
            case ApplicationExitInfo.REASON_CRASH_NATIVE: return "CRASH_NATIVE";
            case ApplicationExitInfo.REASON_DEPENDENCY_DIED: return "DEPENDENCY_DIED";
            case ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE: return "EXCESSIVE_RESOURCE_USAGE";
            case ApplicationExitInfo.REASON_EXIT_SELF: return "EXIT_SELF";
            case ApplicationExitInfo.REASON_INITIALIZATION_FAILURE: return "INITIALIZATION_FAILURE";
            case ApplicationExitInfo.REASON_LOW_MEMORY: return "LOW_MEMORY";
            case ApplicationExitInfo.REASON_OTHER: return "OTHER";
            case ApplicationExitInfo.REASON_PERMISSION_CHANGE: return "PERMISSION_CHANGE";
            case ApplicationExitInfo.REASON_SIGNALED: return "SIGNALED";
            case ApplicationExitInfo.REASON_UNKNOWN: return "UNKNOWN";
            case ApplicationExitInfo.REASON_USER_REQUESTED: return "USER_REQUESTED";
            case ApplicationExitInfo.REASON_USER_STOPPED: return "USER_STOPPED";
            default: return "REASON_" + reason;  // FREEZER, PACKAGE_UPDATED, ... on newer releases
        }
    }

    private static String importanceName(int importance) {
        switch (importance) {
            case ActivityManager.RunningAppProcessInfo.IMPORTANCE_FOREGROUND: return "FOREGROUND";
            case ActivityManager.RunningAppProcessInfo.IMPORTANCE_FOREGROUND_SERVICE: return "FOREGROUND_SERVICE";
            case ActivityManager.RunningAppProcessInfo.IMPORTANCE_TOP_SLEEPING: return "TOP_SLEEPING";
            case ActivityManager.RunningAppProcessInfo.IMPORTANCE_VISIBLE: return "VISIBLE";
            case ActivityManager.RunningAppProcessInfo.IMPORTANCE_PERCEPTIBLE: return "PERCEPTIBLE";
            case ActivityManager.RunningAppProcessInfo.IMPORTANCE_SERVICE: return "SERVICE";
            case ActivityManager.RunningAppProcessInfo.IMPORTANCE_CACHED: return "CACHED";
            case ActivityManager.RunningAppProcessInfo.IMPORTANCE_GONE: return "GONE";
            default: return String.valueOf(importance);
        }
    }
    }
}
