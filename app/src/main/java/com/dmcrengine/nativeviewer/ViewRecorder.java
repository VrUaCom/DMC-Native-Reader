package com.dmcrengine.nativeviewer;

import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.graphics.Canvas;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaFormat;
import android.media.MediaMuxer;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.provider.MediaStore;
import android.view.Surface;

import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.util.Locale;
import java.util.function.Consumer;

/**
 * Records the view's camera into an MP4 with its sound as the core's camera plans
 * it (size, codec, bit rate, frame rate, key frames): Movies/DMC Native
 * Reader on Android 10+, else the app's movie folder. The frames are drawn on
 * the main thread at the frame rate; a worker thread writes them out.
 */
final class ViewRecorder {
    /** Draws one frame of the view at the given size. */
    interface Source {
        void drawCapture(Canvas canvas, int width, int height);

        /** The film's next `frames` sample frames (48 kHz, stereo, interleaved). */
        short[] readSound(int frames);
    }


    private static final int SOUND_RATE = 48000;

    private final Handler main = new Handler(Looper.getMainLooper());
    private final ContentResolver resolver;
    private final Source source;
    private final MediaCodec codec;
    private final Surface surface;
    private final MediaMuxer muxer;
    private final ParcelFileDescriptor descriptor;
    private final Uri uri;
    private final String where;
    private final int width;
    private final int height;
    private final int frameMs;
    private Thread drain;
    private volatile boolean running;
    private volatile int samples;
    // The sound: read with each frame as far as the clock went, encoded on the worker.
    private MediaCodec audio;
    private final java.util.ArrayDeque<short[]> pending = new java.util.ArrayDeque<>();
    private long startNs;
    private long soundRead;
    private int soundOffset;
    private long soundSent;
    private boolean soundEnded;

    private final Runnable tick = new Runnable() {
        @Override public void run() {
            if (!running) return;
            frame();
            main.postDelayed(this, frameMs);
        }
    };

    private ViewRecorder(ContentResolver resolver, Source source, MediaCodec codec, Surface surface, MediaMuxer muxer,
                         ParcelFileDescriptor descriptor, Uri uri, String where, int width, int height, int fps) {
        this.resolver = resolver;
        this.source = source;
        this.codec = codec;
        this.surface = surface;
        this.muxer = muxer;
        this.descriptor = descriptor;
        this.uri = uri;
        this.where = where;
        this.width = width;
        this.height = height;
        this.frameMs = Math.max(1, Math.round(1000.0f / Math.max(1, fps)));
    }

    /**
     * Starts a recording as NativeBridge.cameraPlan(1, ...) says ({width, height, codec, bits per
     * second, fps, key frame ms, ...}); throws when the device cannot.
     */
    static ViewRecorder start(Context context, int[] plan, Source source) throws IOException {
        final int width = plan[0];
        final int height = plan[1];
        final String mime = plan[2] == 1 ? MediaFormat.MIMETYPE_VIDEO_HEVC : MediaFormat.MIMETYPE_VIDEO_AVC;
        final MediaFormat format = MediaFormat.createVideoFormat(mime, width, height);
        format.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface);
        format.setInteger(MediaFormat.KEY_BIT_RATE, plan[3]);
        format.setInteger(MediaFormat.KEY_FRAME_RATE, plan[4]);
        format.setFloat(MediaFormat.KEY_I_FRAME_INTERVAL, plan[5] / 1000.0f);
        // An encoder that takes this size, codec and rate, or a clear no.
        final String encoder = new android.media.MediaCodecList(android.media.MediaCodecList.REGULAR_CODECS)
                .findEncoderForFormat(format);
        if (encoder == null) {
            throw new IOException("this phone has no " + (plan[2] == 1 ? "H.265" : "H.264") + " encoder for "
                    + width + "\u00d7" + height + " at " + plan[4] + " fps");
        }
        final String name = "dmc-" + new java.text.SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US)
                .format(new java.util.Date()) + ".mp4";
        final ContentResolver resolver = context.getContentResolver();
        Uri uri = null;
        ParcelFileDescriptor descriptor = null;
        MediaMuxer muxer;
        String where;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            final ContentValues values = new ContentValues();
            values.put(MediaStore.Video.Media.DISPLAY_NAME, name);
            values.put(MediaStore.Video.Media.MIME_TYPE, "video/mp4");
            values.put(MediaStore.Video.Media.RELATIVE_PATH, "Movies/DMC Native Reader");
            values.put(MediaStore.Video.Media.IS_PENDING, 1);
            uri = resolver.insert(MediaStore.Video.Media.EXTERNAL_CONTENT_URI, values);
            if (uri == null) throw new IOException("no place for the video");
            descriptor = resolver.openFileDescriptor(uri, "rw");
            if (descriptor == null) {
                resolver.delete(uri, null, null);
                throw new IOException("no place for the video");
            }
            muxer = new MediaMuxer(descriptor.getFileDescriptor(), MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4);
            where = "Movies/DMC Native Reader/" + name;
        } else {
            final File dir = context.getExternalFilesDir(Environment.DIRECTORY_MOVIES);
            if (dir == null || !(dir.isDirectory() || dir.mkdirs())) throw new IOException("no place for the video");
            final File file = new File(dir, name);
            muxer = new MediaMuxer(file.getPath(), MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4);
            where = file.getPath();
        }
        MediaCodec codec = null;
        try {
            codec = MediaCodec.createByCodecName(encoder);
            codec.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
            final Surface surface = codec.createInputSurface();
            codec.start();
            final ViewRecorder recorder = new ViewRecorder(resolver, source, codec, surface, muxer, descriptor, uri,
                    where, width, height, plan[4]);
            recorder.audio = soundEncoder();
            recorder.begin();
            return recorder;
        } catch (IOException | RuntimeException error) {
            if (codec != null) codec.release();
            muxer.release();
            if (descriptor != null) descriptor.close();
            if (uri != null) resolver.delete(uri, null, null);
            throw error instanceof IOException ? (IOException) error : new IOException(error);
        }
    }

    /** An AAC encoder, or null: the video is then written without sound. */
    private static MediaCodec soundEncoder() {
        final MediaFormat format = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_AAC, SOUND_RATE, 2);
        format.setInteger(MediaFormat.KEY_AAC_PROFILE, MediaCodecInfo.CodecProfileLevel.AACObjectLC);
        format.setInteger(MediaFormat.KEY_BIT_RATE, 160_000);
        MediaCodec codec = null;
        try {
            codec = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_AAC);
            codec.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
            codec.start();
            return codec;
        } catch (IOException | RuntimeException error) {
            if (codec != null) codec.release();
            return null;
        }
    }

    private void begin() {
        running = true;
        startNs = System.nanoTime();
        drain = new Thread(this::drainLoop, "view-recorder");
        drain.start();
        main.post(tick);
    }

    /** Draws the view into the next frame of the video. */
    private void frame() {
        try {
            final Canvas canvas = surface.lockHardwareCanvas();
            try {
                canvas.drawColor(0xff000000);
                source.drawCapture(canvas, width, height);
            } finally {
                surface.unlockCanvasAndPost(canvas);
            }
        } catch (RuntimeException ignored) {
            // A frame the encoder could not take: the next one follows.
        }
        if (audio == null) return;
        final long due = (System.nanoTime() - startNs) * SOUND_RATE / 1_000_000_000L - soundRead;
        if (due <= 0L) return;
        final int frames = (int) Math.min(due, SOUND_RATE);
        final short[] sound = source.readSound(frames);
        soundRead += frames;
        synchronized (pending) {
            pending.add(sound != null ? sound : new short[frames * 2]);
        }
    }

    /** Ends the recording; done gets where it was saved, or null when nothing was written. */
    void stop(Consumer<String> done) {
        if (!running) return;
        running = false;
        main.removeCallbacks(tick);
        try {
            codec.signalEndOfInputStream();
        } catch (RuntimeException ignored) {
            // The worker below still closes the file.
        }
        new Thread(() -> {
            try {
                drain.join(5000);
            } catch (InterruptedException ignored) {
                Thread.currentThread().interrupt();
            }
            final String saved = finish();
            main.post(() -> done.accept(saved));
        }, "view-recorder-stop").start();
    }

    /** Hands the encoder what sound is waiting, and its end after the last. */
    private void feedSound() {
        while (!soundEnded) {
            final short[] next;
            synchronized (pending) {
                next = pending.peek();
            }
            if (next == null && running) return;
            final int index = audio.dequeueInputBuffer(0);
            if (index < 0) return;
            final long timeUs = soundSent * 1_000_000L / SOUND_RATE;
            if (next == null) {
                audio.queueInputBuffer(index, 0, 0, timeUs, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                soundEnded = true;
                return;
            }
            final ByteBuffer room = audio.getInputBuffer(index);
            room.clear();
            final int count = Math.min(room.remaining() / 4 * 2, next.length - soundOffset);
            room.order(java.nio.ByteOrder.nativeOrder()).asShortBuffer().put(next, soundOffset, count);
            audio.queueInputBuffer(index, 0, count * 2, timeUs, 0);
            soundSent += count / 2;
            soundOffset += count;
            if (soundOffset >= next.length) {
                soundOffset = 0;
                synchronized (pending) {
                    pending.poll();
                }
            }
        }
    }

    /** One encoder's way into the file. */
    private static final class Track {
        final MediaCodec codec;
        final boolean video;
        int id = -1;
        long first = -1L;
        long last = -1L;
        boolean ended;

        Track(MediaCodec codec, boolean video) {
            this.codec = codec;
            this.video = video;
        }
    }

    private void drainLoop() {
        final Track video = new Track(codec, true);
        Track sound = audio == null ? null : new Track(audio, false);
        boolean started = false;
        long idleSince = 0L;
        final long begun = System.currentTimeMillis();
        while (true) {
            boolean moved = false;
            if (sound != null) {
                try {
                    feedSound();
                    // Before the file starts only the format is taken, never a sample.
                    if (!sound.ended && (started || sound.id < 0)) moved = drain(sound, started, 0L);
                } catch (RuntimeException error) {
                    if (!started) sound = null;  // no sound then, but the video
                    else sound.ended = true;
                }
                if (sound != null && sound.id < 0 && System.currentTimeMillis() - begun > 3000L) sound = null;
            }
            try {
                if (!video.ended && (started || video.id < 0)) moved |= drain(video, started, 5_000L);
            } catch (RuntimeException error) {
                return;
            }
            if (!started && video.id >= 0 && (sound == null || sound.id >= 0)) {
                muxer.start();
                started = true;
                moved = true;
            }
            if (video.ended && (sound == null || sound.ended)) return;
            if (moved) {
                idleSince = 0L;
                continue;
            }
            // After the end was asked for, give the encoders two seconds at most.
            if (!running) {
                if (idleSince == 0L) idleSince = System.currentTimeMillis();
                else if (System.currentTimeMillis() - idleSince > 2000L) return;
            }
            if (!started) android.os.SystemClock.sleep(2L);
        }
    }

    /** Takes one step of an encoder's output; false: there was none. */
    private boolean drain(Track track, boolean started, long waitUs) {
        final MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        final int index = track.codec.dequeueOutputBuffer(info, waitUs);
        if (index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
            if (track.id < 0) track.id = muxer.addTrack(track.codec.getOutputFormat());
            return true;
        }
        if (index < 0) return false;
        final ByteBuffer data = track.codec.getOutputBuffer(index);
        if ((info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0) info.size = 0;
        if (data != null && info.size > 0 && started && track.id >= 0) {
            if (track.first < 0L) track.first = track.video ? info.presentationTimeUs : 0L;
            info.presentationTimeUs = Math.max(track.last + 1L, info.presentationTimeUs - track.first);
            track.last = info.presentationTimeUs;
            data.position(info.offset);
            data.limit(info.offset + info.size);
            muxer.writeSampleData(track.id, data, info);
            if (track.video) samples++;
        }
        track.codec.releaseOutputBuffer(index, false);
        if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) track.ended = true;
        return true;
    }

    private String finish() {
        boolean written = samples > 0;
        try {
            codec.stop();
        } catch (RuntimeException ignored) {
            // Already stopped by an error.
        }
        codec.release();
        if (audio != null) {
            try {
                audio.stop();
            } catch (RuntimeException ignored) {
                // Already stopped by an error.
            }
            audio.release();
        }
        surface.release();
        try {
            if (written) muxer.stop();
        } catch (RuntimeException error) {
            written = false;
        }
        muxer.release();
        try {
            if (descriptor != null) descriptor.close();
        } catch (IOException ignored) {
            // The file is complete; only the handle failed to close.
        }
        if (uri != null) {
            if (written) {
                final ContentValues values = new ContentValues();
                values.put(MediaStore.Video.Media.IS_PENDING, 0);
                resolver.update(uri, values, null, null);
            } else {
                resolver.delete(uri, null, null);
            }
        } else if (!written) {
            new File(where).delete();
        }
        return written ? where : null;
    }
}
