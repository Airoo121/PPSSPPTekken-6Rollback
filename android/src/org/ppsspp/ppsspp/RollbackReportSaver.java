package org.ppsspp.ppsspp;

import android.app.Activity;
import android.app.DownloadManager;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Intent;
import android.media.MediaScannerConnection;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.provider.MediaStore;
import android.util.Log;
import android.widget.Toast;

import androidx.core.content.FileProvider;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;

// Report a Problem: the report .zip is written to the app cache (cache/report/).
// Modes:
//   "<path>|save"               -> copy directly to top-level Download/
//   "<path>|save_open"          -> copy directly to top-level Download/, then open Downloads app
//   "<path>|open_downloads"     -> open Downloads app without duplicating the file
//   "<path>|share"              -> open Android Share sheet (Discord, Messenger, etc.)
//   "<path>|save_github|<url>"  -> finish saving to top-level Download/ first, then open GitHub URL
public class RollbackReportSaver {
	private static final String TAG = "RollbackReportSaver";
	private static final String REPORT_EMAIL = "mlogen2@gmail.com";

	public static boolean publish(final Activity activity, String params) {
		int bar = params.indexOf('|');
		if (bar <= 0) {
			return false;
		}
		final File report = new File(params.substring(0, bar));
		final String rest = params.substring(bar + 1);
		if (rest.equals("open_downloads")) {
			openDownloads(activity);
			return true;
		}
		if (!report.exists()) {
			toast(activity, "The report file is missing. Try Report a Problem again.");
			return false;
		}
		if (rest.equals("share")) {
			return share(activity, report);
		}
		if (rest.equals("email")) {
			return email(activity, report);
		}
		final boolean openAfterSave = rest.equals("save_open");
		final String githubUrl = rest.startsWith("save_github|")
			? rest.substring("save_github|".length())
			: null;

		new Thread(new Runnable() {
			@Override
			public void run() {
				boolean ok;
				try {
					ok = copyToDownloads(activity, report);
				} catch (Exception e) {
					Log.e(TAG, "Saving " + report + " failed: " + e);
					ok = false;
				}
				if (ok) {
					toast(activity, "Saved to Downloads: " + report.getName());
					if (openAfterSave) {
						openDownloads(activity);
					} else if (githubUrl != null && !githubUrl.isEmpty()) {
						openBrowserUrl(activity, githubUrl);
					}
				} else {
					toast(activity, "Could not save to Downloads. Use \"Share report\" instead.");
				}
			}
		}, "ReportSave").start();
		return true;
	}

	private static boolean share(Activity activity, File report) {
		try {
			Uri uri = Build.VERSION.SDK_INT >= 24
				? FileProvider.getUriForFile(activity, activity.getPackageName() + ".rollbackupdate", report)
				: Uri.fromFile(report);
			Intent intent = new Intent(Intent.ACTION_SEND);
			intent.setType("application/zip");
			intent.putExtra(Intent.EXTRA_STREAM, uri);
			intent.putExtra(Intent.EXTRA_SUBJECT, report.getName());
			intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
			Intent chooser = Intent.createChooser(intent, "Share problem report");
			chooser.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
			activity.startActivity(chooser);
			return true;
		} catch (Exception e) {
			Log.e(TAG, "Sharing " + report + " failed: " + e);
			toast(activity, "The share menu could not be opened.");
			return false;
		}
	}

	// Opens an email app with the report attached and the report address filled in.
	private static boolean email(Activity activity, File report) {
		try {
			Uri uri = Build.VERSION.SDK_INT >= 24
				? FileProvider.getUriForFile(activity, activity.getPackageName() + ".rollbackupdate", report)
				: Uri.fromFile(report);
			Intent intent = new Intent(Intent.ACTION_SEND);
			intent.setType("application/zip");
			intent.putExtra(Intent.EXTRA_EMAIL, new String[] { REPORT_EMAIL });
			intent.putExtra(Intent.EXTRA_SUBJECT, "RollbackPSPTekken problem report " + report.getName());
			intent.putExtra(Intent.EXTRA_TEXT, "What happened:\n\nWhen (time, round):\n\nWi-Fi, mobile data or cable:\n\n");
			intent.putExtra(Intent.EXTRA_STREAM, uri);
			intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
			Intent chooser = Intent.createChooser(intent, "Email report to " + REPORT_EMAIL);
			chooser.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
			activity.startActivity(chooser);
			return true;
		} catch (Exception e) {
			Log.e(TAG, "Emailing " + report + " failed: " + e);
			toast(activity, "No email app found. Send the report to " + REPORT_EMAIL + " another way.");
			return false;
		}
	}

	private static void openDownloads(final Activity activity) {
		activity.runOnUiThread(new Runnable() {
			@Override
			public void run() {
				try {
					Intent intent = new Intent(DownloadManager.ACTION_VIEW_DOWNLOADS);
					intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
					activity.startActivity(intent);
				} catch (Exception e) {
					try {
						Intent fallback = new Intent(Intent.ACTION_GET_CONTENT);
						fallback.setType("application/zip");
						fallback.addCategory(Intent.CATEGORY_OPENABLE);
						activity.startActivity(Intent.createChooser(fallback, "Open Downloads"));
					} catch (Exception e2) {
						Log.w(TAG, "Could not open Downloads app: " + e2);
					}
				}
			}
		});
	}

	private static void openBrowserUrl(final Activity activity, final String url) {
		activity.runOnUiThread(new Runnable() {
			@Override
			public void run() {
				try {
					Intent intent = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
					intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
					activity.startActivity(intent);
				} catch (Exception e) {
					Log.e(TAG, "Opening GitHub URL failed: " + e);
					toast(activity, "Could not open browser for GitHub.");
				}
			}
		});
	}

	private static boolean copyToDownloads(Activity activity, File src) throws Exception {
		if (Build.VERSION.SDK_INT >= 29) {
			ContentResolver resolver = activity.getContentResolver();
			ContentValues values = new ContentValues();
			values.put(MediaStore.Downloads.DISPLAY_NAME, src.getName());
			values.put(MediaStore.Downloads.MIME_TYPE, "application/zip");
			// Save directly into top-level Download/ so it shows up immediately
			// at the top of Downloads and Recent in every file picker.
			values.put(MediaStore.Downloads.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS);
			values.put(MediaStore.Downloads.IS_PENDING, 1);
			Uri item = resolver.insert(MediaStore.Downloads.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY), values);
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
			values.put(MediaStore.Downloads.IS_PENDING, 0);
			resolver.update(item, values, null, null);
			Log.i(TAG, "Saved " + src.getName() + " directly to Download/");
			return true;
		}

		// Android 9 and older: directly into the public Download folder.
		File dir = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS);
		if (!dir.exists() && !dir.mkdirs()) {
			return false;
		}
		File dst = new File(dir, src.getName());
		try (InputStream in = new FileInputStream(src); OutputStream out = new FileOutputStream(dst)) {
			copy(in, out);
		}
		MediaScannerConnection.scanFile(activity, new String[] { dst.getAbsolutePath() }, new String[] { "application/zip" }, null);
		return true;
	}

	private static void toast(final Activity activity, final String message) {
		activity.runOnUiThread(new Runnable() {
			@Override
			public void run() {
				Toast.makeText(activity, message, Toast.LENGTH_LONG).show();
			}
		});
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
