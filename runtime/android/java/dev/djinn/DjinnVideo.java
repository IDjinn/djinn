package dev.djinn;

import android.app.Activity;
import android.graphics.SurfaceTexture;
import android.media.MediaPlayer;
import android.net.Uri;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import android.opengl.GLES11Ext;
import android.opengl.GLES20;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Build;
import android.view.Surface;

import java.io.File;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.util.HashMap;

/**
 * Video for a native app (libs/ui: Video). A MediaPlayer decodes into a SurfaceTexture; each frame is drawn with OpenGL ES
 * into a small texture that fits the box the element is drawn in, read back as RGBA pixels and handed to the runtime
 * (nativeFrame), which keeps the newest one for the app thread. The app draws that picture through its own renderer like any
 * other, so a video is clipped, scrolled, rounded and layered like the rest of the page. Everything of one player runs on its own
 * thread; the calls from the app only post to it.
 */
public final class DjinnVideo {
    static native void nativeFrame(int handle, ByteBuffer pixels, int width, int height);

    static native void nativeEvent(int handle, int kind);

    public static final int PREPARING = 0;
    public static final int READY = 1;
    public static final int PLAYING = 2;
    public static final int PAUSED = 3;
    public static final int ENDED = 4;
    public static final int FAILED = 5;

    private static final HashMap<Integer, Player> players = new HashMap<>();
    private static int next = 1;

    private DjinnVideo() {
    }

    private static Player find(int handle) {
        synchronized (players) {
            return players.get(handle);
        }
    }

    /** Opens a player for a content:// uri, a file:// uri or a file path. Returns its handle. */
    public static int open(Activity activity, String source, int maxWidth, int maxHeight) {
        Player player;
        synchronized (players) {
            int handle = next++;
            player = new Player(handle, activity, source, Math.max(16, maxWidth), Math.max(16, maxHeight));
            players.put(handle, player);
        }
        player.start();
        return player.handle;
    }

    public static void close(int handle) {
        Player player;
        synchronized (players) {
            player = players.remove(handle);
        }
        if (player != null) {
            player.release();
        }
    }

    public static void play(int handle) {
        Player player = find(handle);
        if (player != null) {
            player.play();
        }
    }

    public static void pause(int handle) {
        Player player = find(handle);
        if (player != null) {
            player.pause();
        }
    }

    public static void seek(int handle, int position) {
        Player player = find(handle);
        if (player != null) {
            player.seek(position);
        }
    }

    public static int position(int handle) {
        Player player = find(handle);
        return player == null ? 0 : player.position();
    }

    public static int duration(int handle) {
        Player player = find(handle);
        return player == null ? 0 : player.duration;
    }

    public static int state(int handle) {
        Player player = find(handle);
        return player == null ? FAILED : player.state;
    }

    public static void setLoop(int handle, boolean on) {
        Player player = find(handle);
        if (player != null) {
            player.setLoop(on);
        }
    }

    public static void setVolume(int handle, int volume) {
        Player player = find(handle);
        if (player != null) {
            player.setVolume(volume);
        }
    }

    private static final class Player implements SurfaceTexture.OnFrameAvailableListener, MediaPlayer.OnPreparedListener,
            MediaPlayer.OnCompletionListener, MediaPlayer.OnErrorListener {
        final int handle;
        final Activity activity;
        final String source;
        final int maxWidth;
        final int maxHeight;
        final HandlerThread thread;
        final Handler handler;

        volatile int state = PREPARING;
        volatile int duration;
        volatile boolean released;
        boolean loop;
        int volume = 100;

        MediaPlayer media;
        SurfaceTexture texture;
        Surface surface;
        EGLDisplay display = EGL14.EGL_NO_DISPLAY;
        EGLContext context = EGL14.EGL_NO_CONTEXT;
        EGLSurface pbuffer = EGL14.EGL_NO_SURFACE;
        int program;
        int external;
        int target;
        int framebuffer;
        int outWidth;
        int outHeight;
        ByteBuffer pixels;
        final float[] matrix = new float[16];
        FloatBuffer quad;

        Player(int handle, Activity activity, String source, int maxWidth, int maxHeight) {
            this.handle = handle;
            this.activity = activity;
            this.source = source;
            this.maxWidth = maxWidth;
            this.maxHeight = maxHeight;
            thread = new HandlerThread("djinn-video-" + handle);
            thread.start();
            handler = new Handler(thread.getLooper());
        }

        void start() {
            handler.post(new Runnable() {
                @Override
                public void run() {
                    try {
                        setup();
                    } catch (Exception error) {
                        fail();
                    }
                }
            });
        }

        private void fail() {
            state = FAILED;
            nativeEvent(handle, 3);
        }

        private void setup() throws Exception {
            display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
            int[] version = new int[2];
            EGL14.eglInitialize(display, version, 0, version, 1);
            int[] attributes = {EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT, EGL14.EGL_SURFACE_TYPE, EGL14.EGL_PBUFFER_BIT,
                EGL14.EGL_RED_SIZE, 8, EGL14.EGL_GREEN_SIZE, 8, EGL14.EGL_BLUE_SIZE, 8, EGL14.EGL_ALPHA_SIZE, 8, EGL14.EGL_NONE};
            EGLConfig[] configs = new EGLConfig[1];
            int[] count = new int[1];
            EGL14.eglChooseConfig(display, attributes, 0, configs, 0, 1, count, 0);
            if (count[0] == 0) {
                throw new IllegalStateException("no EGL config");
            }
            context = EGL14.eglCreateContext(display, configs[0], EGL14.EGL_NO_CONTEXT, new int[] {EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE}, 0);
            pbuffer = EGL14.eglCreatePbufferSurface(display, configs[0], new int[] {EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE}, 0);
            if (!EGL14.eglMakeCurrent(display, pbuffer, pbuffer, context)) {
                throw new IllegalStateException("eglMakeCurrent");
            }
            program = program("attribute vec4 aPos; attribute vec2 aTex; uniform mat4 uST; varying vec2 vTex;"
                + "void main() { gl_Position = vec4(aPos.x, -aPos.y, 0.0, 1.0); vTex = (uST * vec4(aTex, 0.0, 1.0)).xy; }",
                "#extension GL_OES_EGL_image_external : require\nprecision mediump float; varying vec2 vTex; uniform samplerExternalOES uTex;"
                + "void main() { gl_FragColor = texture2D(uTex, vTex); }");
            int[] names = new int[1];
            GLES20.glGenTextures(1, names, 0);
            external = names[0];
            GLES20.glBindTexture(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, external);
            GLES20.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_LINEAR);
            GLES20.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_MAG_FILTER, GLES20.GL_LINEAR);
            GLES20.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_WRAP_S, GLES20.GL_CLAMP_TO_EDGE);
            GLES20.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_WRAP_T, GLES20.GL_CLAMP_TO_EDGE);
            float[] vertices = {-1f, -1f, 0f, 0f, 1f, -1f, 1f, 0f, -1f, 1f, 0f, 1f, 1f, 1f, 1f, 1f};
            quad = ByteBuffer.allocateDirect(vertices.length * 4).order(ByteOrder.nativeOrder()).asFloatBuffer();
            quad.put(vertices).position(0);
            texture = new SurfaceTexture(external);
            texture.setOnFrameAvailableListener(this, handler);
            surface = new Surface(texture);
            media = new MediaPlayer();
            media.setSurface(surface);
            Uri uri = source.contains("://") ? Uri.parse(source) : Uri.fromFile(new File(source));
            media.setDataSource(activity, uri);
            media.setOnPreparedListener(this);
            media.setOnCompletionListener(this);
            media.setOnErrorListener(this);
            media.setLooping(loop);
            media.prepareAsync();
        }

        private int program(String vertex, String fragment) {
            int vs = shader(GLES20.GL_VERTEX_SHADER, vertex);
            int fs = shader(GLES20.GL_FRAGMENT_SHADER, fragment);
            int id = GLES20.glCreateProgram();
            GLES20.glAttachShader(id, vs);
            GLES20.glAttachShader(id, fs);
            GLES20.glLinkProgram(id);
            return id;
        }

        private int shader(int type, String text) {
            int id = GLES20.glCreateShader(type);
            GLES20.glShaderSource(id, text);
            GLES20.glCompileShader(id);
            return id;
        }

        @Override
        public void onPrepared(MediaPlayer player) {
            int width = Math.max(2, player.getVideoWidth());
            int height = Math.max(2, player.getVideoHeight());
            double scale = Math.min(1.0, Math.min((double) maxWidth / width, (double) maxHeight / height));
            outWidth = Math.max(2, ((int) Math.round(width * scale)) & ~1);
            outHeight = Math.max(2, ((int) Math.round(height * scale)) & ~1);
            int[] names = new int[1];
            GLES20.glGenTextures(1, names, 0);
            target = names[0];
            GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, target);
            GLES20.glTexImage2D(GLES20.GL_TEXTURE_2D, 0, GLES20.GL_RGBA, outWidth, outHeight, 0, GLES20.GL_RGBA, GLES20.GL_UNSIGNED_BYTE, null);
            GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_LINEAR);
            GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MAG_FILTER, GLES20.GL_LINEAR);
            GLES20.glGenFramebuffers(1, names, 0);
            framebuffer = names[0];
            GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, framebuffer);
            GLES20.glFramebufferTexture2D(GLES20.GL_FRAMEBUFFER, GLES20.GL_COLOR_ATTACHMENT0, GLES20.GL_TEXTURE_2D, target, 0);
            pixels = ByteBuffer.allocateDirect(outWidth * outHeight * 4).order(ByteOrder.nativeOrder());
            duration = Math.max(0, player.getDuration());
            state = READY;
            nativeEvent(handle, 1);
            // the first frame of a video that is not started shows too: a started-and-stopped player renders it (silently)
            player.setVolume(0f, 0f);
            player.start();
            player.pause();
            if (duration > 0) {
                player.seekTo(0);
            }
            player.setVolume(volume / 100f, volume / 100f);
        }

        @Override
        public void onFrameAvailable(SurfaceTexture source) {
            if (released || framebuffer == 0) {
                return;
            }
            try {
                texture.updateTexImage();
                texture.getTransformMatrix(matrix);
                GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, framebuffer);
                GLES20.glViewport(0, 0, outWidth, outHeight);
                GLES20.glUseProgram(program);
                GLES20.glActiveTexture(GLES20.GL_TEXTURE0);
                GLES20.glBindTexture(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, external);
                GLES20.glUniform1i(GLES20.glGetUniformLocation(program, "uTex"), 0);
                GLES20.glUniformMatrix4fv(GLES20.glGetUniformLocation(program, "uST"), 1, false, matrix, 0);
                int position = GLES20.glGetAttribLocation(program, "aPos");
                int coordinate = GLES20.glGetAttribLocation(program, "aTex");
                quad.position(0);
                GLES20.glVertexAttribPointer(position, 2, GLES20.GL_FLOAT, false, 16, quad);
                GLES20.glEnableVertexAttribArray(position);
                quad.position(2);
                GLES20.glVertexAttribPointer(coordinate, 2, GLES20.GL_FLOAT, false, 16, quad);
                GLES20.glEnableVertexAttribArray(coordinate);
                GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4);
                pixels.position(0);
                GLES20.glReadPixels(0, 0, outWidth, outHeight, GLES20.GL_RGBA, GLES20.GL_UNSIGNED_BYTE, pixels);
                pixels.position(0);
                nativeFrame(handle, pixels, outWidth, outHeight);
            } catch (RuntimeException error) {
                // a frame that cannot be drawn is skipped
            }
        }

        @Override
        public void onCompletion(MediaPlayer player) {
            state = ENDED;
            nativeEvent(handle, 2);
        }

        @Override
        public boolean onError(MediaPlayer player, int what, int extra) {
            // a stream without a duration cannot seek: that call fails, the player stays usable
            if (what != Integer.MIN_VALUE) {
                fail();
            }
            return true;
        }

        void play() {
            handler.post(new Runnable() {
                @Override
                public void run() {
                    try {
                        if (media != null && state != PREPARING && state != FAILED) {
                            if (state == ENDED && duration > 0) {
                                media.seekTo(0);
                            }
                            media.start();
                            state = PLAYING;
                        }
                    } catch (IllegalStateException error) {
                        fail();
                    }
                }
            });
        }

        void pause() {
            handler.post(new Runnable() {
                @Override
                public void run() {
                    try {
                        if (media != null && state == PLAYING) {
                            media.pause();
                            state = PAUSED;
                        }
                    } catch (IllegalStateException error) {
                        fail();
                    }
                }
            });
        }

        void seek(final int position) {
            handler.post(new Runnable() {
                @Override
                public void run() {
                    try {
                        if (media != null && state != PREPARING && state != FAILED && duration > 0) {
                            if (Build.VERSION.SDK_INT >= 26) {
                                media.seekTo(position, MediaPlayer.SEEK_CLOSEST);
                            } else {
                                media.seekTo(position);
                            }
                            if (state == ENDED) {
                                state = PAUSED;
                            }
                        }
                    } catch (IllegalStateException error) {
                        fail();
                    }
                }
            });
        }

        int position() {
            try {
                MediaPlayer current = media;
                return released || current == null || state == PREPARING || state == FAILED ? 0 : current.getCurrentPosition();
            } catch (IllegalStateException error) {
                return 0;
            }
        }

        void setLoop(final boolean on) {
            loop = on;
            handler.post(new Runnable() {
                @Override
                public void run() {
                    if (media != null && state != FAILED) {
                        try {
                            media.setLooping(on);
                        } catch (IllegalStateException error) {
                            // not ready yet: applied when it is
                        }
                    }
                }
            });
        }

        void setVolume(final int level) {
            volume = Math.max(0, Math.min(100, level));
            handler.post(new Runnable() {
                @Override
                public void run() {
                    if (media != null && state != FAILED) {
                        try {
                            media.setVolume(volume / 100f, volume / 100f);
                        } catch (IllegalStateException error) {
                            // not ready yet: applied when it is
                        }
                    }
                }
            });
        }

        void release() {
            released = true;
            handler.post(new Runnable() {
                @Override
                public void run() {
                    try {
                        if (media != null) {
                            media.release();
                        }
                        if (texture != null) {
                            texture.release();
                        }
                        if (surface != null) {
                            surface.release();
                        }
                        if (display != EGL14.EGL_NO_DISPLAY) {
                            EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
                            if (pbuffer != EGL14.EGL_NO_SURFACE) {
                                EGL14.eglDestroySurface(display, pbuffer);
                            }
                            if (context != EGL14.EGL_NO_CONTEXT) {
                                EGL14.eglDestroyContext(display, context);
                            }
                            EGL14.eglTerminate(display);
                        }
                    } catch (RuntimeException error) {
                        // released anyway
                    }
                    thread.quitSafely();
                }
            });
        }
    }
}
