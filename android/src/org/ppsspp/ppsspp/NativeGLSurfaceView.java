package org.ppsspp.ppsspp;

// Touch-enabled GLSurfaceView.
// Used when javaGL = true.

import android.annotation.SuppressLint;
import android.content.Context;
import android.opengl.GLSurfaceView;
import android.view.MotionEvent;

public class NativeGLSurfaceView extends GLSurfaceView {
	public NativeGLSurfaceView(Context context) {
		super(context);
	}

	@SuppressLint("ClickableViewAccessibility")
	@Override
	public boolean onTouchEvent(final MotionEvent ev) {
		// Deliver this gesture's events as they arrive instead of batched to the
		// next display frame (up to ~16 ms less touch latency for on-screen buttons).
		if (ev.getActionMasked() == MotionEvent.ACTION_DOWN) {
			requestUnbufferedDispatch(ev);
		}
		NativeApp.processTouchEvent(ev);
		return true;
	}
}
