package com.genymobile.scrcpy;

import android.content.ClipData;
import android.hardware.display.VirtualDisplay;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaFormat;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.Build;
import android.os.IBinder;
import android.os.Looper;
import android.os.SystemClock;
import android.view.InputDevice;
import android.view.InputEvent;
import android.view.KeyCharacterMap;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;

import java.io.DataInputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;

public final class Server {
    private static final int CODEC_H264 = 0x68323634;
    private static final int CODEC_H265 = 0x68323635;
    private static final int CODEC_RAW  = 0x00726177;

    private static final long FLAG_CONFIG   = 1L << 62;
    private static final long FLAG_KEYFRAME = 1L << 61;

    private static int scid = 0x12345678;
    private static int maxSize = 0;
    private static int bitRate = 8000000;
    private static int maxFps = 0;
    private static boolean useHevc = false;
    private static boolean audioEnabled = true;
    private static boolean controlEnabled = true;
    private static boolean turnScreenOff = false;
    private static boolean stayAwake = false;
    private static int newDispW = 0;
    private static int newDispH = 0;
    private static int newDispDpi = 240;

    private static volatile boolean running = true;
    private static int videoW = 1080;
    private static int videoH = 1920;

    private static Object inputManagerObj;
    private static Method injectInputMethod;
    private static Object clipboardObj;
    private static Method setClipMethod;

    public static void main(String[] args) throws Exception {
        if (Looper.getMainLooper() == null) {
            Looper.prepareMainLooper();
        }
        parseArgs(args);

        String sockName = String.format("scrcpy_%08x", scid);
        LocalSocket videoSock = connectSocket(sockName);
        LocalSocket audioSock = audioEnabled ? connectSocket(sockName) : null;
        LocalSocket ctrlSock  = controlEnabled ? connectSocket(sockName) : null;

        OutputStream videoOut = videoSock.getOutputStream();
        byte[] nameBytes = new byte[64];
        byte[] model = Build.MODEL.getBytes(StandardCharsets.UTF_8);
        System.arraycopy(model, 0, nameBytes, 0, Math.min(model.length, 63));
        videoOut.write(nameBytes);
        writeInt32BE(videoOut, useHevc ? CODEC_H265 : CODEC_H264);
        videoOut.flush();

        if (audioSock != null) {
            OutputStream audioOut = audioSock.getOutputStream();
            writeInt32BE(audioOut, CODEC_RAW);
            audioOut.flush();
            startAudioThread(audioOut);
        }

        int oldStayOn = -1;
        android.content.ContentResolver stayCr = null;
        if (stayAwake) {
            try {
                Class<?> at = Class.forName("android.app.ActivityThread");
                Object thread = at.getMethod("systemMain").invoke(null);
                android.content.Context sysCtx = (android.content.Context) at.getMethod("getSystemContext").invoke(thread);
                stayCr = sysCtx.createPackageContext("com.android.shell", 0).getContentResolver();
                oldStayOn = android.provider.Settings.Global.getInt(stayCr, "stay_on_while_plugged_in", 0);
                android.provider.Settings.Global.putInt(stayCr, "stay_on_while_plugged_in", 7);
            } catch (Throwable ignored) {}
        }

        if (turnScreenOff) {
            setScreenPower(false);
        }

        if (ctrlSock != null) {
            initInputAndClipboard();
            startControlThread(ctrlSock);
        }

        try {
            streamVideo(videoOut);
        } finally {
            running = false;
            if (stayCr != null && oldStayOn >= 0) {
                try { android.provider.Settings.Global.putInt(stayCr, "stay_on_while_plugged_in", oldStayOn); } catch (Throwable ignored) {}
            }
            if (turnScreenOff) {
                setScreenPower(true);
            }
            try { videoSock.close(); } catch (Throwable ignored) {}
            if (audioSock != null) try { audioSock.close(); } catch (Throwable ignored) {}
            if (ctrlSock != null) try { ctrlSock.close(); } catch (Throwable ignored) {}
        }
    }

    private static void parseArgs(String[] args) {
        for (int i = 1; i < args.length; i++) {
            String a = args[i];
            int eq = a.indexOf('=');
            if (eq <= 0) continue;
            String k = a.substring(0, eq);
            String v = a.substring(eq + 1);
            switch (k) {
                case "scid":            scid = (int) Long.parseLong(v, 16); break;
                case "max_size":        maxSize = Integer.parseInt(v); break;
                case "video_bit_rate":  bitRate = Integer.parseInt(v); break;
                case "max_fps":         maxFps = Integer.parseInt(v); break;
                case "video_codec":     useHevc = "h265".equalsIgnoreCase(v); break;
                case "audio":           audioEnabled = "true".equalsIgnoreCase(v); break;
                case "control":         controlEnabled = "true".equalsIgnoreCase(v); break;
                case "turn_screen_off": turnScreenOff = "true".equalsIgnoreCase(v); break;
                case "stay_awake":      stayAwake = "true".equalsIgnoreCase(v); break;
                case "new_display": {
                    int slash = v.indexOf('/');
                    String res = (slash >= 0) ? v.substring(0, slash) : v;
                    if (slash >= 0) newDispDpi = Integer.parseInt(v.substring(slash + 1));
                    int x = res.indexOf('x');
                    if (x > 0) {
                        newDispW = Integer.parseInt(res.substring(0, x));
                        newDispH = Integer.parseInt(res.substring(x + 1));
                    }
                    break;
                }
                default: break;
            }
        }
    }

    private static LocalSocket connectSocket(String name) throws IOException {
        LocalSocket sock = new LocalSocket();
        sock.connect(new LocalSocketAddress(name));
        return sock;
    }

    private static void streamVideo(OutputStream out) throws Exception {
        int[] dispSize = (newDispW > 0 && newDispH > 0) ? new int[]{ newDispW, newDispH } : getDisplaySize();
        int dw = dispSize[0];
        int dh = dispSize[1];
        if (maxSize > 0 && (dw > maxSize || dh > maxSize)) {
            if (dw >= dh) {
                dh = (dh * maxSize) / dw;
                dw = maxSize;
            } else {
                dw = (dw * maxSize) / dh;
                dh = maxSize;
            }
        }
        dw &= ~7;
        dh &= ~7;
        videoW = dw;
        videoH = dh;

        // Send session header (MSB=1 + width + height)
        byte[] sess = new byte[12];
        sess[0] = (byte) 0x80;
        putInt32BE(sess, 4, dw);
        putInt32BE(sess, 8, dh);
        out.write(sess);
        out.flush();

        String mime = useHevc ? MediaFormat.MIMETYPE_VIDEO_HEVC : MediaFormat.MIMETYPE_VIDEO_AVC;
        MediaFormat fmt = MediaFormat.createVideoFormat(mime, dw, dh);
        fmt.setInteger(MediaFormat.KEY_BIT_RATE, bitRate);
        fmt.setInteger(MediaFormat.KEY_FRAME_RATE, maxFps > 0 ? maxFps : 60);
        fmt.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface);
        fmt.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 10);
        if (maxFps > 0) {
            fmt.setFloat("max-fps-to-encoder", (float) maxFps);
        }

        MediaCodec codec = MediaCodec.createEncoderByType(mime);
        codec.configure(fmt, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
        Surface surface = codec.createInputSurface();
        Object displayHandle = attachVirtualDisplay(surface, dispSize[0], dispSize[1], dw, dh);
        codec.start();

        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        byte[] hdr = new byte[12];
        byte[] pkt = new byte[1024 * 1024];

        while (running) {
            int idx = codec.dequeueOutputBuffer(info, 50000);
            if (idx >= 0) {
                ByteBuffer buf = codec.getOutputBuffer(idx);
                if (buf != null && info.size > 0) {
                    if (info.size > pkt.length) pkt = new byte[info.size];
                    buf.position(info.offset);
                    buf.limit(info.offset + info.size);
                    buf.get(pkt, 0, info.size);

                    long ptsFlags = info.presentationTimeUs & ((1L << 61) - 1);
                    if ((info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0) ptsFlags |= FLAG_CONFIG;
                    if ((info.flags & MediaCodec.BUFFER_FLAG_KEY_FRAME) != 0) ptsFlags |= FLAG_KEYFRAME;

                    putInt64BE(hdr, 0, ptsFlags);
                    putInt32BE(hdr, 8, info.size);
                    out.write(hdr);
                    out.write(pkt, 0, info.size);
                    out.flush();
                }
                codec.releaseOutputBuffer(idx, false);
            }
        }

        codec.stop();
        codec.release();
        detachVirtualDisplay(displayHandle);
        surface.release();
    }

    private static int[] getDisplaySize() {
        try {
            Class<?> dmg = Class.forName("android.hardware.display.DisplayManagerGlobal");
            Object inst = dmg.getMethod("getInstance").invoke(null);
            Object info = dmg.getMethod("getDisplayInfo", int.class).invoke(inst, 0);
            int w = info.getClass().getField("logicalWidth").getInt(info);
            int h = info.getClass().getField("logicalHeight").getInt(info);
            return new int[]{ w, h };
        } catch (Throwable t) {
            return new int[]{ 1080, 1920 };
        }
    }

    private static Object attachVirtualDisplay(Surface surface, int dw, int dh, int vw, int vh) {
        try {
            Class<?> sc = Class.forName("android.view.SurfaceControl");
            IBinder token = (IBinder) sc.getMethod("createDisplay", String.class, boolean.class)
                    .invoke(null, "tiglescrcpy", false);
            sc.getMethod("openTransaction").invoke(null);
            try {
                sc.getMethod("setDisplaySurface", IBinder.class, Surface.class).invoke(null, token, surface);
                sc.getMethod("setDisplayProjection", IBinder.class, int.class, android.graphics.Rect.class, android.graphics.Rect.class)
                        .invoke(null, token, 0, new android.graphics.Rect(0, 0, dw, dh), new android.graphics.Rect(0, 0, vw, vh));
                sc.getMethod("setDisplayLayerStack", IBinder.class, int.class).invoke(null, token, 0);
            } finally {
                sc.getMethod("closeTransaction").invoke(null);
            }
            return token;
        } catch (Throwable ignored) {}

        try {
            Class<?> at = Class.forName("android.app.ActivityThread");
            Object thread = at.getMethod("systemMain").invoke(null);
            android.content.Context sysCtx = (android.content.Context) at.getMethod("getSystemContext").invoke(thread);
            android.content.Context shellCtx = sysCtx.createPackageContext("com.android.shell", 0);
            android.hardware.display.DisplayManager dm =
                    (android.hardware.display.DisplayManager) shellCtx.getSystemService(android.content.Context.DISPLAY_SERVICE);
            int flags = (newDispW > 0 && newDispH > 0)
                    ? (1 | 8 | 64 | 1024) // PUBLIC | OWN_CONTENT_ONLY | SUPPORTS_TOUCH | TRUSTED
                    : (1 | 16);           // PUBLIC | AUTO_MIRROR
            int dpi = (newDispW > 0 && newDispH > 0 && newDispDpi > 0) ? newDispDpi : 160;
            return dm.createVirtualDisplay("tiglescrcpy", vw, vh, dpi, surface, flags);
        } catch (Throwable t) {
            t.printStackTrace(System.err);
            return null;
        }
    }

    private static void detachVirtualDisplay(Object handle) {
        if (handle == null) return;
        try {
            if (handle instanceof IBinder) {
                Class.forName("android.view.SurfaceControl").getMethod("destroyDisplay", IBinder.class).invoke(null, handle);
            } else if (handle instanceof VirtualDisplay) {
                ((VirtualDisplay) handle).release();
            }
        } catch (Throwable ignored) {}
    }

    private static void startAudioThread(final OutputStream out) {
        Thread t = new Thread(new Runnable() {
            @Override
            public void run() {
            try {
                int rate = 48000;
                int ch = AudioFormat.CHANNEL_IN_STEREO;
                int enc = AudioFormat.ENCODING_PCM_16BIT;
                int minBuf = AudioRecord.getMinBufferSize(rate, ch, enc);
                int bufSize = Math.max(minBuf, 4096 * 4);
                AudioRecord rec = new AudioRecord.Builder()
                        .setAudioSource(8 /* REMOTE_SUBMIX */)
                        .setAudioFormat(new AudioFormat.Builder().setSampleRate(rate).setChannelMask(ch).setEncoding(enc).build())
                        .setBufferSizeInBytes(bufSize)
                        .build();
                if (rec.getState() != AudioRecord.STATE_INITIALIZED) {
                    rec.release();
                    return;
                }
                rec.startRecording();
                byte[] pcm = new byte[4096];
                byte[] hdr = new byte[12];
                while (running) {
                    int n = rec.read(pcm, 0, pcm.length);
                    if (n > 0) {
                        long pts = SystemClock.uptimeMillis() * 1000L;
                        putInt64BE(hdr, 0, pts & ((1L << 61) - 1));
                        putInt32BE(hdr, 8, n);
                        out.write(hdr);
                        out.write(pcm, 0, n);
                        out.flush();
                    }
                }
                rec.stop();
                rec.release();
            } catch (Throwable ignored) {}
            }
        });
        t.setDaemon(true);
        t.start();
    }

    private static void initInputAndClipboard() {
        try {
            Class<?> imCls;
            try {
                imCls = Class.forName("android.hardware.input.InputManagerGlobal");
            } catch (ClassNotFoundException e) {
                imCls = Class.forName("android.hardware.input.InputManager");
            }
            inputManagerObj = imCls.getMethod("getInstance").invoke(null);
            injectInputMethod = imCls.getMethod("injectInputEvent", InputEvent.class, int.class);
        } catch (Throwable ignored) {}

        try {
            Class<?> sm = Class.forName("android.os.ServiceManager");
            IBinder b = (IBinder) sm.getMethod("getService", String.class).invoke(null, "clipboard");
            Class<?> stub = Class.forName("android.content.IClipboard$Stub");
            clipboardObj = stub.getMethod("asInterface", IBinder.class).invoke(null, b);
            for (Method m : clipboardObj.getClass().getMethods()) {
                if ("setPrimaryClip".equals(m.getName())) {
                    setClipMethod = m;
                    break;
                }
            }
        } catch (Throwable ignored) {}
    }

    private static void startControlThread(final LocalSocket sock) {
        Thread t = new Thread(new Runnable() {
            @Override
            public void run() {
            try {
                DataInputStream in = new DataInputStream(sock.getInputStream());
                KeyCharacterMap kcm = KeyCharacterMap.load(KeyCharacterMap.VIRTUAL_KEYBOARD);
                MotionEvent.PointerProperties[] props = new MotionEvent.PointerProperties[4];
                MotionEvent.PointerCoords[] coords = new MotionEvent.PointerCoords[4];
                for (int i = 0; i < 4; i++) {
                    props[i] = new MotionEvent.PointerProperties();
                    coords[i] = new MotionEvent.PointerCoords();
                }
                long[] downTime = { 0 };
                long[] activeIds = { -1, -1, -1, -1 };
                float[] px = new float[4];
                float[] py = new float[4];
                int pointerCount = 0;

                while (running) {
                    int type = in.readUnsignedByte();
                    switch (type) {
                        case 0: { // INJECT_KEYCODE
                            int action = in.readUnsignedByte();
                            int keycode = in.readInt();
                            int repeat = in.readInt();
                            int meta = in.readInt();
                            long now = SystemClock.uptimeMillis();
                            injectEvent(new KeyEvent(now, now, action, keycode, repeat, meta, KeyCharacterMap.VIRTUAL_KEYBOARD, 0, 0, InputDevice.SOURCE_KEYBOARD));
                            break;
                        }
                        case 1: { // INJECT_TEXT
                            int len = in.readInt();
                            byte[] utf8 = new byte[len];
                            in.readFully(utf8);
                            String s = new String(utf8, StandardCharsets.UTF_8);
                            KeyEvent[] evs = kcm.getEvents(s.toCharArray());
                            if (evs != null) {
                                for (KeyEvent e : evs) injectEvent(e);
                            }
                            break;
                        }
                        case 2: { // INJECT_TOUCH_EVENT
                            int action = in.readUnsignedByte();
                            long pid = in.readLong();
                            int x = in.readInt();
                            int y = in.readInt();
                            int sw = in.readUnsignedShort();
                            int sh = in.readUnsignedShort();
                            int p16 = in.readUnsignedShort();
                            int actionBtn = in.readInt();
                            int buttons = in.readInt();

                            float sx = (sw > 0) ? (x * (float) videoW / sw) : x;
                            float sy = (sh > 0) ? (y * (float) videoH / sh) : y;
                            int pIdx = -1;
                            for (int i = 0; i < pointerCount; i++) {
                                if (activeIds[i] == pid) { pIdx = i; break; }
                            }
                            if (pIdx == -1 && (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) && pointerCount < 4) {
                                pIdx = pointerCount++;
                                activeIds[pIdx] = pid;
                            }
                            if (pIdx >= 0) {
                                px[pIdx] = sx;
                                py[pIdx] = sy;
                                long now = SystemClock.uptimeMillis();
                                if (pointerCount == 1 && action == MotionEvent.ACTION_DOWN) downTime[0] = now;
                                int act = action;
                                if (pointerCount > 1 && action == MotionEvent.ACTION_DOWN) {
                                    act = MotionEvent.ACTION_POINTER_DOWN | (pIdx << MotionEvent.ACTION_POINTER_INDEX_SHIFT);
                                } else if (pointerCount > 1 && action == MotionEvent.ACTION_UP) {
                                    act = MotionEvent.ACTION_POINTER_UP | (pIdx << MotionEvent.ACTION_POINTER_INDEX_SHIFT);
                                }
                                for (int i = 0; i < pointerCount; i++) {
                                    props[i].id = i;
                                    props[i].toolType = MotionEvent.TOOL_TYPE_FINGER;
                                    coords[i].x = px[i];
                                    coords[i].y = py[i];
                                    coords[i].pressure = (action == MotionEvent.ACTION_UP) ? 0f : (p16 / 65535f);
                                    coords[i].size = 1f;
                                }
                                MotionEvent me = MotionEvent.obtain(downTime[0], now, act, pointerCount, props, coords, 0, buttons, 1f, 1f, 0, 0, InputDevice.SOURCE_TOUCHSCREEN, 0);
                                injectEvent(me);
                                me.recycle();
                                if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                                    for (int i = pIdx; i + 1 < pointerCount; i++) {
                                        activeIds[i] = activeIds[i + 1];
                                        px[i] = px[i + 1];
                                        py[i] = py[i + 1];
                                    }
                                    pointerCount--;
                                }
                            }
                            break;
                        }
                        case 3: { // INJECT_SCROLL_EVENT
                            int x = in.readInt();
                            int y = in.readInt();
                            int sw = in.readUnsignedShort();
                            int sh = in.readUnsignedShort();
                            short hs = in.readShort();
                            short vs = in.readShort();
                            int buttons = in.readInt();
                            float sx = (sw > 0) ? (x * (float) videoW / sw) : x;
                            float sy = (sh > 0) ? (y * (float) videoH / sh) : y;
                            props[0].id = 0;
                            props[0].toolType = MotionEvent.TOOL_TYPE_MOUSE;
                            coords[0].x = sx;
                            coords[0].y = sy;
                            coords[0].setAxisValue(MotionEvent.AXIS_HSCROLL, (hs / 32767f) * 16f);
                            coords[0].setAxisValue(MotionEvent.AXIS_VSCROLL, (vs / 32767f) * 16f);
                            long now = SystemClock.uptimeMillis();
                            MotionEvent me = MotionEvent.obtain(now, now, MotionEvent.ACTION_SCROLL, 1, props, coords, 0, buttons, 1f, 1f, 0, 0, InputDevice.SOURCE_MOUSE, 0);
                            injectEvent(me);
                            me.recycle();
                            break;
                        }
                        case 4: { // BACK_OR_SCREEN_ON
                            int action = in.readUnsignedByte();
                            long now = SystemClock.uptimeMillis();
                            injectEvent(new KeyEvent(now, now, action, KeyEvent.KEYCODE_BACK, 0, 0, KeyCharacterMap.VIRTUAL_KEYBOARD, 0, 0, InputDevice.SOURCE_KEYBOARD));
                            break;
                        }
                        case 5: { // EXPAND_NOTIFICATION_PANEL
                            expandNotifications();
                            break;
                        }
                        case 9: { // SET_CLIPBOARD
                            in.readLong(); // seq
                            boolean paste = in.readUnsignedByte() != 0;
                            int len = in.readInt();
                            byte[] utf8 = new byte[len];
                            in.readFully(utf8);
                            setClipboard(new String(utf8, StandardCharsets.UTF_8));
                            if (paste) {
                                long now = SystemClock.uptimeMillis();
                                injectEvent(new KeyEvent(now, now, KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_PASTE, 0, 0, KeyCharacterMap.VIRTUAL_KEYBOARD, 0, 0, InputDevice.SOURCE_KEYBOARD));
                                injectEvent(new KeyEvent(now, now, KeyEvent.ACTION_UP, KeyEvent.KEYCODE_PASTE, 0, 0, KeyCharacterMap.VIRTUAL_KEYBOARD, 0, 0, InputDevice.SOURCE_KEYBOARD));
                            }
                            break;
                        }
                        case 10: { // SET_DISPLAY_POWER
                            boolean on = in.readUnsignedByte() != 0;
                            setScreenPower(on);
                            break;
                        }
                        default:
                            break;
                    }
                }
            } catch (Throwable ignored) {}
            }
        });
        t.setDaemon(true);
        t.start();
    }

    private static void injectEvent(InputEvent ev) {
        if (inputManagerObj == null || injectInputMethod == null || ev == null) return;
        try {
            injectInputMethod.invoke(inputManagerObj, ev, 0);
        } catch (Throwable ignored) {}
    }

    private static void setScreenPower(boolean on) {
        try {
            Class<?> sc = Class.forName("android.view.SurfaceControl");
            IBinder token = null;
            try {
                token = (IBinder) sc.getMethod("getInternalDisplayToken").invoke(null);
            } catch (Throwable ignored) {
                long[] ids = (long[]) Class.forName("android.view.DisplayControl").getMethod("getPhysicalDisplayIds").invoke(null);
                if (ids != null && ids.length > 0) {
                    token = (IBinder) Class.forName("android.view.DisplayControl").getMethod("getPhysicalDisplayToken", long.class).invoke(null, ids[0]);
                }
            }
            if (token != null) {
                sc.getMethod("setDisplayPowerMode", IBinder.class, int.class).invoke(null, token, on ? 2 : 0);
            }
        } catch (Throwable ignored) {}
    }

    private static void expandNotifications() {
        try {
            Class<?> sm = Class.forName("android.os.ServiceManager");
            IBinder b = (IBinder) sm.getMethod("getService", String.class).invoke(null, "statusbar");
            Class<?> stub = Class.forName("com.android.internal.statusbar.IStatusBarService$Stub");
            Object sb = stub.getMethod("asInterface", IBinder.class).invoke(null, b);
            sb.getClass().getMethod("expandNotificationsPanel").invoke(sb);
        } catch (Throwable ignored) {}
    }

    private static void setClipboard(String text) {
        if (clipboardObj == null || setClipMethod == null) return;
        try {
            ClipData clip = ClipData.newPlainText(null, text);
            int n = setClipMethod.getParameterCount();
            if (n == 3) setClipMethod.invoke(clipboardObj, clip, "com.android.shell", 0);
            else if (n == 2) setClipMethod.invoke(clipboardObj, clip, "com.android.shell");
        } catch (Throwable ignored) {}
    }

    private static void writeInt32BE(OutputStream out, int v) throws IOException {
        out.write((v >>> 24) & 0xFF);
        out.write((v >>> 16) & 0xFF);
        out.write((v >>> 8) & 0xFF);
        out.write(v & 0xFF);
    }

    private static void putInt32BE(byte[] b, int off, int v) {
        b[off]     = (byte) ((v >>> 24) & 0xFF);
        b[off + 1] = (byte) ((v >>> 16) & 0xFF);
        b[off + 2] = (byte) ((v >>> 8) & 0xFF);
        b[off + 3] = (byte) (v & 0xFF);
    }

    private static void putInt64BE(byte[] b, int off, long v) {
        putInt32BE(b, off, (int) (v >>> 32));
        putInt32BE(b, off + 4, (int) v);
    }
}
