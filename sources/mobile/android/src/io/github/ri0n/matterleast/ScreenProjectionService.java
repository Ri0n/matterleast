// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.graphics.Bitmap;
import android.graphics.PixelFormat;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.media.Image;
import android.media.ImageReader;
import android.media.projection.MediaProjection;
import android.media.projection.MediaProjectionManager;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Base64;
import android.util.DisplayMetrics;
import android.view.WindowManager;
import java.io.ByteArrayOutputStream;
import java.nio.ByteBuffer;
import java.util.concurrent.atomic.AtomicReference;

// One explicit consent, one VirtualDisplay, one foreground service. This
// experimental bridge transfers only bounded current frames, not a queue.
// All capture resources are confined to the worker; commands use call/request
// identity and cannot revive a cancelled or replaced projection.
public final class ScreenProjectionService extends Service {
    private static final String CHANNEL = "screen_sharing";
    private static final int NOTIFICATION = 7122;
    private static final String STOP = "stop_screen";
    private static String requestedToken, requestedId;
    private static ScreenProjectionService current;
    private static final Handler MAIN = new Handler(Looper.getMainLooper());

    private String token, request;
    private HandlerThread thread;
    private Handler worker;
    private MediaProjection projection;
    private VirtualDisplay display;
    private ImageReader reader;
    private Bitmap cropped;
    private ByteBuffer compact;
    private final ByteArrayOutputStream encoded = new ByteArrayOutputStream(128 * 1024);
    private final AtomicReference<String> inFlight = new AtomicReference<>();
    private volatile boolean running, publishing;
    private long nextFrame, sequence;
    private int density;

    static boolean start(Context context, String token, String request, int result, Intent data) {
        if (requestedId != null || current != null) return false;
        requestedToken = token;
        requestedId = request;
        try {
            context.startForegroundService(new Intent(context, ScreenProjectionService.class)
                    .putExtra("token", token).putExtra("request", request)
                    .putExtra("result", result).putExtra("grant", data));
            return true;
        } catch (RuntimeException error) {
            requestedToken = requestedId = null;
            return false;
        }
    }

    private static boolean requested(String token, String request) {
        return token != null && request != null && token.equals(requestedToken) && request.equals(requestedId);
    }

    static void stop(Context context, String token, String request) {
        if (!requested(token, request)) return;
        requestedToken = requestedId = null;
        if (current != null && request.equals(current.request) && token.equals(current.token)) {
            current.running = current.publishing = false;
            current.stopSelf();
        } else {
            context.stopService(new Intent(context, ScreenProjectionService.class));
        }
    }

    static void setPublishing(String token, String request, boolean enabled) {
        if (current != null && requested(token, request) && request.equals(current.request)) {
            current.publishing = enabled;
            if (!enabled) current.inFlight.set(null);
        }
    }

    static void frameConsumed(String token, String request, String sequence) {
        if (current != null && requested(token, request) && request.equals(current.request)) {
            String expected = current.inFlight.get();
            if (sequence.equals(expected)) current.inFlight.compareAndSet(expected, null);
        }
    }

    @Override public IBinder onBind(Intent intent) { return null; }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        String nextToken = intent == null ? null : intent.getStringExtra("token");
        String nextRequest = intent == null ? null : intent.getStringExtra("request");
        if (!requested(nextToken, nextRequest)) {
            if (requestedId == null) stopSelf(startId);
            return START_NOT_STICKY;
        }
        if (STOP.equals(intent.getAction())) {
            stopForReason("");
            return START_NOT_STICKY;
        }
        if (running) return START_NOT_STICKY;
        token = nextToken;
        request = nextRequest;
        current = this;
        try {
            NotificationManager manager = getSystemService(NotificationManager.class);
            NotificationChannel channel = new NotificationChannel(CHANNEL, "Screen sharing",
                    NotificationManager.IMPORTANCE_LOW);
            channel.setLockscreenVisibility(Notification.VISIBILITY_PRIVATE);
            manager.createNotificationChannel(channel);
            Intent cancel = new Intent(this, ScreenProjectionService.class).setAction(STOP)
                    .putExtra("token", token).putExtra("request", request)
                    .setData(android.net.Uri.parse("matterleast-screen:" + token + ":" + request));
            PendingIntent action = PendingIntent.getService(this, NOTIFICATION, cancel,
                    PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_ONE_SHOT);
            Notification notification = new Notification.Builder(this, CHANNEL)
                    .setSmallIcon(android.R.drawable.ic_menu_camera)
                    .setContentTitle("MatterLeast")
                    .setContentText("Sharing your screen")
                    .setVisibility(Notification.VISIBILITY_PRIVATE)
                    .setOngoing(true)
                    .addAction(new Notification.Action.Builder(null, "Stop sharing", action).build())
                    .build();
            if (Build.VERSION.SDK_INT >= 29)
                startForeground(NOTIFICATION, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION);
            else
                startForeground(NOTIFICATION, notification);
            final int result = intent.getIntExtra("result", 0);
            final Intent grant = intent.getParcelableExtra("grant");
            if (grant == null) throw new IllegalArgumentException("No capture grant");
            DisplayMetrics metrics = new DisplayMetrics();
            getSystemService(WindowManager.class).getDefaultDisplay().getRealMetrics(metrics);
            density = metrics.densityDpi;
            thread = new HandlerThread("MatterLeastScreenCapture");
            thread.start();
            worker = new Handler(thread.getLooper());
            running = true;
            worker.post(() -> begin(result, grant, metrics.widthPixels, metrics.heightPixels));
        } catch (RuntimeException error) {
            stopForReason("Could not start screen capture");
        }
        return START_NOT_STICKY;
    }

    private void begin(int result, Intent grant, int width, int height) {
        if (!running) return;
        try {
            projection = getSystemService(MediaProjectionManager.class).getMediaProjection(result, grant);
            if (projection == null) throw new IllegalStateException("No projection");
            projection.registerCallback(new MediaProjection.Callback() {
                @Override public void onStop() { MAIN.post(() -> stopForReason("")); }
                @Override public void onCapturedContentResize(int w, int h) {
                    if (!running || display == null) return;
                    try { resize(w, h); }
                    catch (RuntimeException error) {
                        MAIN.post(() -> stopForReason("Screen capture resize failed"));
                    }
                }
            }, worker);
            resize(width, height);
            display = projection.createVirtualDisplay("MatterLeast screen", reader.getWidth(),
                    reader.getHeight(), density, DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR,
                    reader.getSurface(), null, worker);
            if (display == null) throw new IllegalStateException("No virtual display");
            MAIN.post(() -> {
                if (running) CallsWebView.projectionReady(token, request);
            });
        } catch (RuntimeException error) {
            MAIN.post(() -> stopForReason("Could not open the selected screen"));
        }
    }

    private void resize(int width, int height) {
        if (width <= 0 || height <= 0) throw new IllegalArgumentException("Invalid screen size");
        double scale = Math.min(1.0, 1280.0 / Math.max(width, height));
        int w = Math.max(2, ((int) Math.round(width * scale)) & ~1);
        int h = Math.max(2, ((int) Math.round(height * scale)) & ~1);
        if (reader != null && reader.getWidth() == w && reader.getHeight() == h) return;
        ImageReader previous = reader;
        reader = ImageReader.newInstance(w, h, PixelFormat.RGBA_8888, 2);
        reader.setOnImageAvailableListener(this::readFrame, worker);
        if (display != null) {
            display.resize(w, h, density);
            display.setSurface(reader.getSurface());
        }
        if (previous != null) previous.close();
        releaseBitmaps();
    }

    private void readFrame(ImageReader source) {
        if (source != reader) return;
        try (Image image = source.acquireLatestImage()) {
            long now = SystemClock.elapsedRealtime();
            if (image == null || !running || !publishing || now < nextFrame || inFlight.get() != null)
                return;
            nextFrame = now + 125; // Initial prototype: at most 8 fps.
            Image.Plane plane = image.getPlanes()[0];
            if (plane.getPixelStride() != 4 || plane.getRowStride() % 4 != 0) return;
            int width = image.getWidth(), height = image.getHeight();
            int rowBytes = width * 4;
            int stride = plane.getRowStride();
            if (stride < rowBytes) return;
            if (cropped == null || cropped.getWidth() != width || cropped.getHeight() != height) {
                releaseBitmaps();
                cropped = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
            }
            ByteBuffer pixels = plane.getBuffer();
            pixels.rewind();
            if (pixels.remaining() < (long)(height - 1) * stride + rowBytes) return;
            if (stride == rowBytes) {
                cropped.copyPixelsFromBuffer(pixels);
            } else {
                // ImageReader can omit the padding of its final row.
                // Copy only valid pixels, never assume paddedWidth*height.
                if (compact == null || compact.capacity() != rowBytes * height)
                    compact = ByteBuffer.allocateDirect(rowBytes * height);
                compact.clear();
                int limit = pixels.limit();
                for (int row = 0; row < height; ++row) {
                    pixels.limit(limit);
                    pixels.position(row * stride);
                    pixels.limit(row * stride + rowBytes);
                    compact.put(pixels);
                }
                compact.flip();
                cropped.copyPixelsFromBuffer(compact);
            }
            encoded.reset();
            if (!cropped.compress(Bitmap.CompressFormat.JPEG, 68, encoded)) return;
            if (encoded.size() > 256000) {
                encoded.reset();
                if (!cropped.compress(Bitmap.CompressFormat.JPEG, 45, encoded)) return;
            }
            if (encoded.size() > 256000) return;
            String jpeg = Base64.encodeToString(encoded.toByteArray(), Base64.NO_WRAP);
            String frame = Long.toString(++sequence);
            if (!inFlight.compareAndSet(null, frame)) return;
            MAIN.post(() -> {
                if (!running || !publishing || !CallsWebView.deliverScreenFrame(token, request, frame, jpeg)) {
                    inFlight.compareAndSet(frame, null);
                    return;
                }
                MAIN.postDelayed(() -> {
                    if (running && publishing && frame.equals(inFlight.get()))
                        stopForReason("Screen frame bridge stopped responding");
                }, 5000);
            });
        } catch (RuntimeException error) {
            if (running) MAIN.post(() -> stopForReason("Screen frame capture failed"));
        }
    }

    private void stopForReason(String reason) {
        running = publishing = false;
        if (requested(token, request)) {
            requestedToken = requestedId = null;
            CallsWebView.projectionStopped(token, request, reason);
        }
        stopSelf();
    }

    private void releaseBitmaps() {
        if (cropped != null) cropped.recycle();
        cropped = null;
        compact = null;
    }

    @Override public void onDestroy() {
        running = publishing = false;
        inFlight.set(null);
        if (requested(token, request)) {
            requestedToken = requestedId = null;
            CallsWebView.projectionStopped(token, request, "");
        }
        if (worker != null) worker.post(() -> {
            if (display != null) display.release();
            if (reader != null) reader.close();
            if (projection != null) projection.stop();
            display = null;
            reader = null;
            projection = null;
            releaseBitmaps();
            thread.quitSafely();
            MAIN.post(() -> { if (current == this) current = null; });
        });
        else if (current == this) current = null;
        super.onDestroy();
    }
}
