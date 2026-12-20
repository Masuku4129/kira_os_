package org.kiraos.forge;

import android.content.Context;
import android.content.res.AssetManager;
import dev.kira.forge.storage.KiraGuestBootstrap;
import java.io.IOException;
import java.nio.file.Path;
import java.nio.file.Paths;

/** The packaged entry point. Opens only the verified bundled or retained local guest. */
public final class ForgeApkActivity extends GuestTerminalActivity {
    @Override protected GuestTerminalSession.Opener createOpener(Context context) {
        final AssetManager assets = context.getAssets();
        final Path files = context.getFilesDir().toPath();
        final Path nativeDir = Paths.get(context.getApplicationInfo().nativeLibraryDir);
        return () -> {
            KiraGuestBootstrap.Result installed = KiraGuestBootstrap.prepare(files,
                    new KiraGuestBootstrap.Asset(872780L, BuildConfig.GUEST_KERNEL_SHA,
                            () -> assets.open("guest/kira-arm64.img", AssetManager.ACCESS_STREAMING)),
                    new KiraGuestBootstrap.Asset(16777216L, BuildConfig.GUEST_DISK_SHA,
                            () -> assets.open("guest/kira-arm64.disk", AssetManager.ACCESS_STREAMING)));
            if (installed == KiraGuestBootstrap.Result.CREATED_SYNC_UNCONFIRMED) {
                throw new IOException("Guest bootstrap directory sync was not confirmed");
            }
            return LocalGuestProcess.open(nativeDir, files.resolve(KiraGuestBootstrap.DIRECTORY_NAME));
        };
    }
}
