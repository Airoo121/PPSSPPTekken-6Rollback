package org.ppsspp.ppsspp;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.Signature;
import android.net.Uri;
import android.os.Build;
import android.provider.Settings;
import android.util.Log;
import android.widget.Toast;

import androidx.core.content.FileProvider;

import java.io.File;
import java.util.Arrays;

// Opens the system package installer for a RollbackPSPTekken update APK that
// the native code downloaded and verified (SHA-256). The user approves the
// install; app data (saves, save states, settings) is kept because the
// package name and signing key are the same.
final class RollbackUpdateInstaller {
	private static final String TAG = "RollbackUpdate";

	private RollbackUpdateInstaller() {}

	// The verified update waiting for the "Install unknown apps" permission.
	private static String pendingPath = null;

	// At app start: delete a downloaded update that is already installed (same
	// or older version than the running app). A newer one still waiting to be
	// installed is kept. Runs off the UI thread; reading the APK takes a moment.
	static void cleanupInstalledUpdate(final Activity activity) {
		new Thread(new Runnable() {
			@Override
			public void run() {
				try {
					File apk = new File(new File(activity.getCacheDir(), "updates"), "RollbackPSPTekken-update.apk");
					if (!apk.isFile()) return;
					PackageManager pm = activity.getPackageManager();
					PackageInfo archive = pm.getPackageArchiveInfo(apk.getPath(), 0);
					PackageInfo installed = pm.getPackageInfo(activity.getPackageName(), 0);
					// Unreadable (partial) downloads are removed too; the updater re-downloads.
					if (archive == null || !activity.getPackageName().equals(archive.packageName) ||
						versionCode(archive) <= versionCode(installed)) {
						if (apk.delete()) Log.i(TAG, "Removed the downloaded update (already installed)");
					}
				} catch (Exception e) {
					Log.w(TAG, "Update cleanup skipped: " + e);
				}
			}
		}, "UpdateCleanup").start();
	}

	// Called when the app comes back to the front: if the user just allowed
	// installing updates, continue straight to the Android installer.
	static void resumeIfPending(Activity activity) {
		if (pendingPath == null || Build.VERSION.SDK_INT < 26) return;
		if (!activity.getPackageManager().canRequestPackageInstalls()) return;  // Not allowed (yet).
		final String path = pendingPath;
		pendingPath = null;
		Log.i(TAG, "Install permission granted, continuing the update");
		install(activity, path);
	}

	static boolean install(Activity activity, String path) {
		try {
			File apk = new File(path);
			File dir = new File(activity.getCacheDir(), "updates");
			// Only the file the updater downloaded into its own cache folder.
			if (!apk.isFile() || !apk.getCanonicalPath().startsWith(dir.getCanonicalPath() + File.separator)) {
				return fail(activity, "The downloaded update could not be found.");
			}
			PackageManager pm = activity.getPackageManager();
			int flags = Build.VERSION.SDK_INT >= 28 ? PackageManager.GET_SIGNING_CERTIFICATES : PackageManager.GET_SIGNATURES;
			PackageInfo archive = pm.getPackageArchiveInfo(apk.getPath(), flags);
			if (archive == null || !activity.getPackageName().equals(archive.packageName)) {
				return fail(activity, "The downloaded update is not for this app, so it was not installed.");
			}
			PackageInfo installed = pm.getPackageInfo(activity.getPackageName(), flags);
			if (versionCode(archive) <= versionCode(installed)) {
				return fail(activity, "The downloaded update is not newer than this version.");
			}
			Signature[] newSigners = signers(archive);
			Signature[] oldSigners = signers(installed);
			if (newSigners != null && oldSigners != null && !sameSigners(newSigners, oldSigners)) {
				return fail(activity, "The update is signed with a different key, so Android can't install it over this version.");
			}
			if (Build.VERSION.SDK_INT >= 26 && !pm.canRequestPackageInstalls()) {
				// Remember the verified file: when the user comes back with the
				// permission allowed, the installer opens by itself.
				pendingPath = path;
				Intent settings = new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + activity.getPackageName()));
				activity.startActivity(settings);
				Toast.makeText(activity, "Allow installing updates for RollbackPSPTekken, then go back. The update continues by itself.", Toast.LENGTH_LONG).show();
				return true;
			}
			pendingPath = null;
			Uri uri = Build.VERSION.SDK_INT >= 24
				? FileProvider.getUriForFile(activity, activity.getPackageName() + ".rollbackupdate", apk)
				: Uri.fromFile(apk);
			Intent intent = new Intent(Intent.ACTION_VIEW);
			intent.setDataAndType(uri, "application/vnd.android.package-archive");
			intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
			activity.startActivity(intent);
			return true;
		} catch (Exception e) {
			Log.e(TAG, "Install failed: " + e);
			return fail(activity, "The Android installer could not be opened.");
		}
	}

	private static boolean fail(Activity activity, String message) {
		Log.e(TAG, message);
		Toast.makeText(activity, message, Toast.LENGTH_LONG).show();
		return false;
	}

	@SuppressWarnings("deprecation")
	private static long versionCode(PackageInfo info) {
		return Build.VERSION.SDK_INT >= 28 ? info.getLongVersionCode() : info.versionCode;
	}

	@SuppressWarnings("deprecation")
	private static Signature[] signers(PackageInfo info) {
		if (Build.VERSION.SDK_INT >= 28) {
			if (info.signingInfo == null) return null;
			return info.signingInfo.hasMultipleSigners() ? info.signingInfo.getApkContentsSigners() : info.signingInfo.getSigningCertificateHistory();
		}
		return info.signatures;
	}

	private static boolean sameSigners(Signature[] a, Signature[] b) {
		for (Signature x : a) {
			for (Signature y : b) {
				if (Arrays.equals(x.toByteArray(), y.toByteArray())) return true;
			}
		}
		return false;
	}
}
