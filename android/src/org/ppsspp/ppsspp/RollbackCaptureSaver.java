package org.ppsspp.ppsspp;

import android.app.Activity;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.media.MediaScannerConnection;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.provider.MediaStore;
import android.util.Log;
import android.widget.Toast;

import androidx.documentfile.provider.DocumentFile;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;

// Video Capture & Instant Replay: moves a finished MP4 from the app's private
// cache into the shared Movies collection (Movies/PPSSPP/<Instant Replay|Recordings>)
// so it shows up in Gallery and file managers. Runs off the UI thread.
public class RollbackCaptureSaver {
	private static final String TAG = "RollbackCaptureSaver";

	// params: "<temp path>|<relative folder under Movies>[|<chosen folder content URI>]"
	public static boolean publish(final Activity activity, String params) {
		int bar = params.indexOf('|');
		if (bar <= 0) {
			return false;
		}
		final String path = params.substring(0, bar);
		String rest = params.substring(bar + 1);
		int treeBar = rest.indexOf('|');
		final String folder = treeBar >= 0 ? rest.substring(0, treeBar) : rest;
		final String tree = treeBar >= 0 ? rest.substring(treeBar + 1) : "";
		new Thread(new Runnable() {
			@Override
			public void run() {
				boolean ok = false;
				if (!tree.isEmpty()) {
					// v1.0.5: the folder chosen in Video Capture settings.
					try {
						ok = copyToFolder(activity, new File(path), tree, folder.substring(folder.lastIndexOf('/') + 1));
					} catch (Exception e) {
						Log.e(TAG, "Saving " + path + " to the chosen folder failed: " + e);
						ok = false;
					}
					if (!ok) {
						activity.runOnUiThread(new Runnable() {
							@Override
							public void run() {
								Toast.makeText(activity, "The chosen video folder is not writable. Saved to Movies/PPSSPP instead.", Toast.LENGTH_LONG).show();
							}
						});
					}
				}
				if (!ok) {
					try {
						ok = copyToMovies(activity, new File(path), folder);
					} catch (Exception e) {
						Log.e(TAG, "Publishing " + path + " failed: " + e);
						ok = false;
					}
				}
				if (ok) {
					new File(path).delete();
				} else {
					final String msg = "Video could not be added to the gallery. It is kept in the app folder.";
					activity.runOnUiThread(new Runnable() {
						@Override
						public void run() {
							Toast.makeText(activity, msg, Toast.LENGTH_LONG).show();
						}
					});
				}
			}
		}, "CapturePublish").start();
		return true;
	}

	// Into <chosen folder>/<subfolder>/, through the persisted tree permission.
	private static boolean copyToFolder(Activity activity, File src, String treeUri, String subfolder) throws Exception {
		if (!src.exists()) {
			return false;
		}
		DocumentFile root = DocumentFile.fromTreeUri(activity, Uri.parse(treeUri));
		if (root == null || !root.canWrite()) {
			return false;
		}
		DocumentFile dir = root.findFile(subfolder);
		if (dir == null || !dir.isDirectory()) {
			dir = root.createDirectory(subfolder);
		}
		if (dir == null) {
			return false;
		}
		DocumentFile dst = dir.createFile("video/mp4", src.getName());
		if (dst == null) {
			return false;
		}
		boolean copied = false;
		try (InputStream in = new FileInputStream(src); OutputStream out = activity.getContentResolver().openOutputStream(dst.getUri())) {
			if (out != null) {
				copy(in, out);
				copied = true;
			}
		}
		if (!copied) {
			dst.delete();
			return false;
		}
		Log.i(TAG, "Saved " + src.getName() + " to " + treeUri + " / " + subfolder);
		return true;
	}

	private static boolean copyToMovies(Activity activity, File src, String folder) throws Exception {
		if (!src.exists()) {
			return false;
		}
		if (Build.VERSION.SDK_INT >= 29) {
			ContentResolver resolver = activity.getContentResolver();
			ContentValues values = new ContentValues();
			values.put(MediaStore.Video.Media.DISPLAY_NAME, src.getName());
			values.put(MediaStore.Video.Media.MIME_TYPE, "video/mp4");
			values.put(MediaStore.Video.Media.RELATIVE_PATH, Environment.DIRECTORY_MOVIES + "/" + folder);
			values.put(MediaStore.Video.Media.IS_PENDING, 1);
			Uri collection = MediaStore.Video.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY);
			Uri item = resolver.insert(collection, values);
			if (item == null) {
				return false;
			}
			boolean copied = false;
			try (InputStream in = new FileInputStream(src); OutputStream out = resolver.openOutputStream(item)) {
				if (out != null) {
					copy(in, out);
					copied = true;
				}
			}
			if (!copied) {
				resolver.delete(item, null, null);
				return false;
			}
			values.clear();
			values.put(MediaStore.Video.Media.IS_PENDING, 0);
			resolver.update(item, values, null, null);
			Log.i(TAG, "Saved " + src.getName() + " to Movies/" + folder);
			return true;
		}

		// Android 9 and older: write to the public Movies folder and scan it.
		File dir = new File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_MOVIES), folder);
		if (!dir.exists() && !dir.mkdirs()) {
			return false;
		}
		File dst = new File(dir, src.getName());
		try (InputStream in = new FileInputStream(src); OutputStream out = new FileOutputStream(dst)) {
			copy(in, out);
		}
		MediaScannerConnection.scanFile(activity, new String[] { dst.getAbsolutePath() }, new String[] { "video/mp4" }, null);
		return true;
	}

	private static void copy(InputStream in, OutputStream out) throws Exception {
		byte[] buf = new byte[1 << 16];
		int n;
		while ((n = in.read(buf)) > 0) {
			out.write(buf, 0, n);
		}
		out.flush();
	}
}
