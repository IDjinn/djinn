package dev.djinn;

import android.Manifest;
import android.app.Activity;
import android.app.PendingIntent;
import android.app.RecoverableSecurityException;
import android.content.ClipData;
import android.content.ContentResolver;
import android.content.ContentUris;
import android.content.Intent;
import android.content.IntentSender;
import android.content.pm.PackageManager;
import android.database.ContentObserver;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.provider.MediaStore;
import android.util.Size;

import java.io.ByteArrayOutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;

/**
 * The media store for a native app (libs/android: Media). The runtime shim (runtime/android/android_media.c) calls the static
 * methods from the app's threads and gets bytes back; nothing here keeps a reference to the app's objects. Replies that the
 * system gives later (a permission dialog, the delete confirmation, a content change) go to the native methods below.
 */
public final class DjinnMedia {
    static native void nativeMediaChanged();
    static native void nativePicked(int request, String uris);

    static native void nativePermissionResult(int granted);

    static native void nativeRequestResult(int request, int result);

    public static final int IMAGES = 1;
    public static final int VIDEO = 2;
    public static final int LOCATION = 4;
    static final int PERMISSION_REQUEST = 7001;

    private static ContentObserver observer;

    private DjinnMedia() {
    }

    private static boolean has(Activity activity, String permission) {
        return activity.checkSelfPermission(permission) == PackageManager.PERMISSION_GRANTED;
    }

    /** The media permissions the app holds, as a mask of IMAGES, VIDEO and LOCATION. */
    public static int permissions(Activity activity) {
        int mask = 0;
        if (Build.VERSION.SDK_INT >= 33) {
            if (has(activity, Manifest.permission.READ_MEDIA_IMAGES)) {
                mask |= IMAGES;
            }
            if (has(activity, Manifest.permission.READ_MEDIA_VIDEO)) {
                mask |= VIDEO;
            }
        } else if (has(activity, Manifest.permission.READ_EXTERNAL_STORAGE)) {
            mask |= IMAGES | VIDEO;
        }
        if (Build.VERSION.SDK_INT >= 29 && has(activity, Manifest.permission.ACCESS_MEDIA_LOCATION)) {
            mask |= LOCATION;
        }
        return mask;
    }

    /** Asks for the permissions in 'mask' (the system dialog); the answer arrives in nativePermissionResult. */
    public static void requestPermissions(final Activity activity, int mask) {
        final ArrayList<String> wanted = new ArrayList<>();
        if (Build.VERSION.SDK_INT >= 33) {
            if ((mask & IMAGES) != 0) {
                wanted.add(Manifest.permission.READ_MEDIA_IMAGES);
            }
            if ((mask & VIDEO) != 0) {
                wanted.add(Manifest.permission.READ_MEDIA_VIDEO);
            }
        } else if ((mask & (IMAGES | VIDEO)) != 0) {
            wanted.add(Manifest.permission.READ_EXTERNAL_STORAGE);
        }
        if (Build.VERSION.SDK_INT >= 29 && (mask & LOCATION) != 0) {
            wanted.add(Manifest.permission.ACCESS_MEDIA_LOCATION);
        }
        if (wanted.isEmpty()) {
            nativePermissionResult(permissions(activity));
            return;
        }
        activity.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                activity.requestPermissions(wanted.toArray(new String[0]), PERMISSION_REQUEST);
            }
        });
    }

    /** Called by the activity when the permission dialog is answered. */
    public static void onPermissionResult(Activity activity, int request) {
        if (request == PERMISSION_REQUEST) {
            nativePermissionResult(permissions(activity));
        }
    }

    private static Uri collection() {
        return MediaStore.Files.getContentUri("external");
    }

    private static String selection(int kinds, long bucket, ArrayList<String> args) {
        StringBuilder text = new StringBuilder("(");
        boolean first = true;
        if ((kinds & IMAGES) != 0) {
            text.append("media_type=").append(MediaStore.Files.FileColumns.MEDIA_TYPE_IMAGE);
            first = false;
        }
        if ((kinds & VIDEO) != 0) {
            if (!first) {
                text.append(" OR ");
            }
            text.append("media_type=").append(MediaStore.Files.FileColumns.MEDIA_TYPE_VIDEO);
            first = false;
        }
        if (first) {
            text.append("0");
        }
        text.append(")");
        if (bucket != 0) {
            text.append(" AND bucket_id=?");
            args.add(Long.toString(bucket));
        }
        return text.toString();
    }

    /** How many items match (images and/or video, in one bucket or, with 0, all). */
    public static int count(Activity activity, int kinds, long bucket) {
        ArrayList<String> args = new ArrayList<>();
        String where = selection(kinds, bucket, args);
        try (Cursor cursor = activity.getContentResolver().query(collection(), new String[] {"_id"}, where,
                args.toArray(new String[0]), null)) {
            return cursor == null ? 0 : cursor.getCount();
        } catch (RuntimeException error) {
            return 0;
        }
    }

    private static void putString(ByteBuffer out, String text) {
        byte[] bytes = (text == null ? "" : text).getBytes(StandardCharsets.UTF_8);
        out.putInt(bytes.length);
        out.put(bytes);
    }

    private static byte[] grown(byte[] buffer, int needed) {
        if (needed <= buffer.length) {
            return buffer;
        }
        byte[] bigger = new byte[Math.max(needed, buffer.length * 2)];
        System.arraycopy(buffer, 0, bigger, 0, buffer.length);
        return bigger;
    }

    private static long number(Cursor cursor, String column) {
        int index = cursor.getColumnIndex(column);
        return index < 0 || cursor.isNull(index) ? 0 : cursor.getLong(index);
    }

    private static String text(Cursor cursor, String column) {
        int index = cursor.getColumnIndex(column);
        return index < 0 || cursor.isNull(index) ? "" : cursor.getString(index);
    }

    /**
     * One page of items, newest first (or oldest first), as little-endian bytes: the number of rows, then per row
     * id(8) type(4) size(8) width(4) height(4) taken_ms(8) added_s(8) duration_ms(8) orientation(4) bucket_id(8) and the
     * strings mime, name, bucket name, uri (each a 4 byte length and UTF-8).
     */
    public static byte[] query(Activity activity, int kinds, int offset, int limit, long bucket, boolean newest) {
        ArrayList<String> args = new ArrayList<>();
        String where = selection(kinds, bucket, args);
        ArrayList<String> columns = new ArrayList<>();
        columns.add("_id");
        columns.add("media_type");
        columns.add("mime_type");
        columns.add("_size");
        columns.add("width");
        columns.add("height");
        columns.add("date_added");
        columns.add("_display_name");
        columns.add("bucket_id");
        columns.add("bucket_display_name");
        columns.add("orientation");
        if (Build.VERSION.SDK_INT >= 29) {
            columns.add("datetaken");
            columns.add("duration");
        }
        String order = (Build.VERSION.SDK_INT >= 29 ? "COALESCE(datetaken, date_added * 1000)" : "date_added * 1000")
            + (newest ? " DESC" : " ASC") + ", _id " + (newest ? "DESC" : "ASC");
        Bundle query = new Bundle();
        query.putString(ContentResolver.QUERY_ARG_SQL_SELECTION, where);
        query.putStringArray(ContentResolver.QUERY_ARG_SQL_SELECTION_ARGS, args.toArray(new String[0]));
        query.putString(ContentResolver.QUERY_ARG_SQL_SORT_ORDER, order);
        query.putInt(ContentResolver.QUERY_ARG_LIMIT, limit);
        query.putInt(ContentResolver.QUERY_ARG_OFFSET, offset);
        byte[] buffer = new byte[4096];
        int rows = 0;
        int used = 4;
        try (Cursor cursor = activity.getContentResolver().query(collection(), columns.toArray(new String[0]), query, null)) {
            while (cursor != null && cursor.moveToNext()) {
                long id = number(cursor, "_id");
                int type = (int) number(cursor, "media_type");
                Uri uri = ContentUris.withAppendedId(type == MediaStore.Files.FileColumns.MEDIA_TYPE_VIDEO
                    ? MediaStore.Video.Media.EXTERNAL_CONTENT_URI : MediaStore.Images.Media.EXTERNAL_CONTENT_URI, id);
                String mime = text(cursor, "mime_type");
                String name = text(cursor, "_display_name");
                String bucketName = text(cursor, "bucket_display_name");
                String link = uri.toString();
                int need = used + 76 + 16 + 4 * 4 + 3 * (mime.length() + name.length() + bucketName.length() + link.length());
                buffer = grown(buffer, need);
                ByteBuffer out = ByteBuffer.wrap(buffer).order(ByteOrder.LITTLE_ENDIAN);
                out.position(used);
                out.putLong(id);
                out.putInt(type);
                out.putLong(number(cursor, "_size"));
                out.putInt((int) number(cursor, "width"));
                out.putInt((int) number(cursor, "height"));
                long added = number(cursor, "date_added");
                long taken = number(cursor, "datetaken");
                out.putLong(taken != 0 ? taken : added * 1000);
                out.putLong(added);
                out.putLong(number(cursor, "duration"));
                out.putInt((int) number(cursor, "orientation"));
                out.putLong(number(cursor, "bucket_id"));
                putString(out, mime);
                putString(out, name);
                putString(out, bucketName);
                putString(out, link);
                used = out.position();
                rows++;
            }
        } catch (RuntimeException error) {
            return new byte[0];
        }
        ByteBuffer.wrap(buffer).order(ByteOrder.LITTLE_ENDIAN).putInt(0, rows);
        byte[] result = new byte[used];
        System.arraycopy(buffer, 0, result, 0, used);
        return result;
    }

    /** A thumbnail of at most width x height as JPEG bytes (null when the system has none). */
    public static byte[] thumbnail(Activity activity, String link, int width, int height) {
        try {
            Uri uri = Uri.parse(link);
            Bitmap bitmap;
            if (Build.VERSION.SDK_INT >= 29) {
                bitmap = activity.getContentResolver().loadThumbnail(uri, new Size(width, height), null);
            } else {
                long id = ContentUris.parseId(uri);
                boolean video = link.contains("/video/");
                int kind = Math.max(width, height) > 96 ? MediaStore.Images.Thumbnails.MINI_KIND : MediaStore.Images.Thumbnails.MICRO_KIND;
                bitmap = video ? MediaStore.Video.Thumbnails.getThumbnail(activity.getContentResolver(), id, kind, null)
                    : MediaStore.Images.Thumbnails.getThumbnail(activity.getContentResolver(), id, kind, null);
            }
            if (bitmap == null) {
                return null;
            }
            ByteArrayOutputStream bytes = new ByteArrayOutputStream();
            bitmap.compress(Bitmap.CompressFormat.JPEG, 92, bytes);
            bitmap.recycle();
            return bytes.toByteArray();
        } catch (Exception error) {
            return null;
        }
    }

    /** A file descriptor the caller owns (and closes) for the content of a uri, -1 when it cannot be opened. */
    public static int openFd(Activity activity, String link) {
        try (ParcelFileDescriptor descriptor = activity.getContentResolver().openFileDescriptor(Uri.parse(link), "r")) {
            return descriptor == null ? -1 : descriptor.detachFd();
        } catch (Exception error) {
            return -1;
        }
    }

    /** Starts watching images and video for changes: each one calls nativeMediaChanged. */
    public static void observe(Activity activity, boolean on) {
        ContentResolver resolver = activity.getContentResolver();
        synchronized (DjinnMedia.class) {
            if (observer != null) {
                resolver.unregisterContentObserver(observer);
                observer = null;
            }
            if (on) {
                observer = new ContentObserver(new Handler(Looper.getMainLooper())) {
                    @Override
                    public void onChange(boolean selfChange) {
                        nativeMediaChanged();
                    }
                };
                resolver.registerContentObserver(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, true, observer);
                resolver.registerContentObserver(MediaStore.Video.Media.EXTERNAL_CONTENT_URI, true, observer);
            }
        }
    }

    private static ArrayList<Uri> uris(String joined) {
        ArrayList<Uri> list = new ArrayList<>();
        for (String part : joined.split("\n")) {
            if (!part.isEmpty()) {
                list.add(Uri.parse(part));
            }
        }
        return list;
    }

    /**
     * Deletes the items after the user confirmed it (API 30: one system dialog for all of them; API 29: the confirmation for a
     * file that is not the app's; before that a plain delete). The outcome is reported to nativeRequestResult with 'request'.
     */
    public static void requestDelete(final Activity activity, String joined, final int request) {
        final ArrayList<Uri> list = uris(joined);
        activity.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                try {
                    ContentResolver resolver = activity.getContentResolver();
                    if (Build.VERSION.SDK_INT >= 30) {
                        PendingIntent intent = MediaStore.createDeleteRequest(resolver, list);
                        activity.startIntentSenderForResult(intent.getIntentSender(), request, null, 0, 0, 0);
                        return;
                    }
                    for (Uri uri : list) {
                        resolver.delete(uri, null, null);
                    }
                    nativeRequestResult(request, Activity.RESULT_OK);
                } catch (RecoverableSecurityException error) {
                    try {
                        IntentSender sender = error.getUserAction().getActionIntent().getIntentSender();
                        activity.startIntentSenderForResult(sender, request, null, 0, 0, 0);
                    } catch (IntentSender.SendIntentException failed) {
                        nativeRequestResult(request, Activity.RESULT_CANCELED);
                    }
                } catch (Exception error) {
                    nativeRequestResult(request, Activity.RESULT_CANCELED);
                }
            }
        });
    }

    /** Called by the activity when a system dialog started by requestDelete is answered. */
    public static void onActivityResult(int request, int result, Intent data) {
        if (request == pickRequest) {
            pickRequest = -1;
            StringBuilder joined = new StringBuilder();
            if (result == Activity.RESULT_OK && data != null) {
                if (data.getClipData() != null) {
                    ClipData clip = data.getClipData();
                    for (int i = 0; i < clip.getItemCount(); i++) {
                        if (joined.length() > 0) joined.append('\n');
                        joined.append(clip.getItemAt(i).getUri().toString());
                    }
                } else if (data.getData() != null) {
                    joined.append(data.getData().toString());
                }
            }
            nativePicked(request, joined.toString());
            return;
        }
        nativeRequestResult(request, result);
    }

    private static volatile int pickRequest = -1;

    /** The system document picker for photos and videos (kinds: 1 images, 2 video); the answer goes to nativePicked. */
    public static void pick(final Activity activity, final int kinds, final boolean multiple, final int request) {
        activity.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                Intent open = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                open.addCategory(Intent.CATEGORY_OPENABLE);
                open.setType("*/*");
                ArrayList<String> types = new ArrayList<String>();
                if ((kinds & 1) != 0) types.add("image/*");
                if ((kinds & 2) != 0) types.add("video/*");
                open.putExtra(Intent.EXTRA_MIME_TYPES, types.toArray(new String[0]));
                open.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, multiple);
                pickRequest = request;
                try {
                    activity.startActivityForResult(open, request);
                } catch (Exception error) {
                    pickRequest = -1;
                    nativePicked(request, "");
                }
            }
        });
    }

    /** The system share sheet for the items (one or several), 'mime' being the common type (image&#47;*, video&#47;*, *&#47;*). */
    public static void share(final Activity activity, String joined, String mime) {
        final ArrayList<Uri> list = uris(joined);
        final String type = mime;
        activity.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (list.isEmpty()) {
                    return;
                }
                Intent send = new Intent(list.size() == 1 ? Intent.ACTION_SEND : Intent.ACTION_SEND_MULTIPLE);
                send.setType(type);
                if (list.size() == 1) {
                    send.putExtra(Intent.EXTRA_STREAM, list.get(0));
                } else {
                    send.putParcelableArrayListExtra(Intent.EXTRA_STREAM, list);
                }
                ClipData clip = ClipData.newRawUri("", list.get(0));
                for (int i = 1; i < list.size(); i++) {
                    clip.addItem(new ClipData.Item(list.get(i)));
                }
                send.setClipData(clip);
                send.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                Intent chooser = Intent.createChooser(send, null);
                chooser.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                activity.startActivity(chooser);
            }
        });
    }
}
