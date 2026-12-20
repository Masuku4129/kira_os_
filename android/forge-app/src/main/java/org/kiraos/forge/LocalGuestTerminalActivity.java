package org.kiraos.forge;

import android.content.Context;
import java.nio.file.Path;
import java.nio.file.Paths;

/** Concrete opener for a future packaging app; no launcher registration. */
public final class LocalGuestTerminalActivity extends GuestTerminalActivity {
    @Override protected GuestTerminalSession.Opener createOpener(Context context) {
        Path nativeDir = Paths.get(context.getApplicationInfo().nativeLibraryDir);
        Path guestDir = context.getFilesDir().toPath().resolve("guest");
        return () -> LocalGuestProcess.open(nativeDir, guestDir);
    }
}
