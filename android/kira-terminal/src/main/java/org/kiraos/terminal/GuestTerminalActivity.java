package org.kiraos.terminal;

import android.app.Activity;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.inputmethod.EditorInfo;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/** Android front end for a locally supplied, proven ARM64 guest transport. */
public abstract class GuestTerminalActivity extends Activity {
    private static final int GREEN = Color.rgb(122, 240, 150);
    private final Handler ui = new Handler(Looper.getMainLooper());
    private GuestTerminalSession session;
    private TextView transcript;
    private TextView status;
    private EditText input;

    /** Return an opener that captures only the application context, not this Activity. */
    protected abstract GuestTerminalSession.Opener createOpener(Context applicationContext);

    private final Runnable redraw = new Runnable() {
        @Override public void run() {
            String snapshot = session.snapshot();
            if (!snapshot.contentEquals(transcript.getText())) transcript.setText(snapshot);
            status.setText(session.status());
            ui.postDelayed(this, 200);
        }
    };

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        Object retained = getLastNonConfigurationInstance();
        session = retained instanceof GuestTerminalSession
                ? (GuestTerminalSession) retained
                : new GuestTerminalSession(createOpener(getApplicationContext()));
        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        layout.setPadding(16, 16, 16, 16);
        layout.setBackgroundColor(Color.BLACK);
        status = mono();
        layout.addView(status);
        ScrollView scroll = new ScrollView(this);
        transcript = mono();
        transcript.setTextIsSelectable(true);
        scroll.addView(transcript);
        layout.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
        input = new EditText(this);
        input.setSingleLine(true);
        input.setTypeface(Typeface.MONOSPACE);
        input.setTextColor(GREEN);
        input.setHintTextColor(GREEN);
        input.setHint("KIRA>");
        input.setImeOptions(EditorInfo.IME_ACTION_SEND);
        input.setFilters(new android.text.InputFilter[] {
                new android.text.InputFilter.LengthFilter(SerialTranscript.MAX_LINE_BYTES) });
        input.setOnEditorActionListener((view, action, event) -> {
            if (action != EditorInfo.IME_ACTION_SEND) return false;
            submit();
            return true;
        });
        layout.addView(input);
        Button send = new Button(this);
        send.setText("Send to KIRA");
        send.setOnClickListener(v -> submit());
        layout.addView(send);
        Button stop = new Button(this);
        stop.setText("Close local guest");
        stop.setOnClickListener(v -> finish());
        layout.addView(stop);
        setContentView(layout);
    }

    private TextView mono() {
        TextView view = new TextView(this);
        view.setTextColor(GREEN);
        view.setTypeface(Typeface.MONOSPACE);
        return view;
    }

    private void submit() {
        try {
            if (session.submit(input.getText().toString())) input.setText("");
            else input.setError("Guest not connected or input queue is full");
        } catch (IllegalArgumentException ex) {
            input.setError("Use one short line");
        }
    }

    @Override public Object onRetainNonConfigurationInstance() { return session; }

    @Override protected void onStart() {
        super.onStart();
        ui.post(redraw);
    }

    @Override protected void onStop() {
        ui.removeCallbacks(redraw);
        super.onStop();
    }

    @Override protected void onDestroy() {
        if (!isChangingConfigurations()) session.close();
        super.onDestroy();
    }
}
