package org.ppsspp.ppsspp;

// Touch-enabled SurfaceView.
// Supports simple multitouch and pressure.
// Used by the Vulkan backend.

import android.annotation.SuppressLint;
import android.content.Context;
import android.view.MotionEvent;
import android.view.SurfaceView;

public class NativeSurfaceView extends SurfaceView {
	public NativeSurfaceView(Context context) {
		super(context);
	}

	@SuppressLint("ClickableViewAccessibility")
	@Override
	public boolean onTouchEvent(final MotionEvent ev) {
		if (ev.getAction() == MotionEvent.ACTION_UP) {
			super.performClick();
		}
		// Deliver this gesture's events as they arrive instead of batched to the
		// next display frame (up to ~16 ms less touch latency for on-screen buttons).
		if (ev.getActionMasked() == MotionEvent.ACTION_DOWN) {
			requestUnbufferedDispatch(ev);
		}
		NativeApp.processTouchEvent(ev);
		return true;
	}
}
