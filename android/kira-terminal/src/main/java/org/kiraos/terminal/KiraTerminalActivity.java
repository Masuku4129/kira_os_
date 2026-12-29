package org.kiraos.terminal;

import android.content.Context;
import android.content.res.AssetManager;
import org.json.JSONException;
import org.json.JSONObject;
import org.kiraos.terminal.storage.KiraGuestBootstrap;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Path;
import java.nio.file.Paths;

public final class KiraTerminalActivity extends GuestTerminalActivity {
    private static final String PREFIX = "guest/";
    private static final String KERNEL = "kira-arm64.img";
    private static final String DISK = "kira-arm64.disk";

    @Override protected GuestTerminalSession.Opener createOpener(Context context) {
        final AssetManager assets = context.getAssets();
        final Path files = context.getFilesDir().toPath();
        final Path nativeDir = Paths.get(context.getApplicationInfo().nativeLibraryDir);
        return () -> {
            try {
                JSONObject manifest = readManifest(assets);
                if (manifest.getInt("schema") != 1 || !manifest.getString("profile").equals("arm64-qemu")
                        || !manifest.getString("source_commit").matches("[0-9a-f]{40}")) {
                    throw new IOException("Unexpected KIRA guest manifest");
                }
                JSONObject entries = manifest.getJSONObject("files");
                if (entries.length() != 2) throw new IOException("Unexpected guest file list");
                KiraGuestBootstrap.Result installed = KiraGuestBootstrap.prepare(files,
                        asset(assets, entries.getJSONObject(KERNEL), KERNEL, 16L << 20),
                        asset(assets, entries.getJSONObject(DISK), DISK, 256L << 20));
                if (installed == KiraGuestBootstrap.Result.CREATED_SYNC_UNCONFIRMED) {
                    throw new IOException("Guest bootstrap directory sync was not confirmed");
                }
                return LocalGuestProcess.open(nativeDir, files.resolve(KiraGuestBootstrap.DIRECTORY_NAME));
            } catch (JSONException | IllegalArgumentException e) {
                throw new IOException("Invalid KIRA guest manifest", e);
            }
        };
    }

    private static KiraGuestBootstrap.Asset asset(AssetManager assets, JSONObject entry, String name, long max)
            throws JSONException, IOException {
        long size = entry.getLong("size_bytes");
        if (size <= 0 || size > max) throw new IOException("Unusable KIRA guest image size");
        return new KiraGuestBootstrap.Asset(size, entry.getString("sha256"),
                () -> assets.open(PREFIX + name, AssetManager.ACCESS_STREAMING));
    }

    private static JSONObject readManifest(AssetManager assets) throws IOException, JSONException {
        try (InputStream input = assets.open(PREFIX + "arm64-qemu-manifest.json")) {
            ByteArrayOutputStream output = new ByteArrayOutputStream();
            byte[] buffer = new byte[1024];
            for (int n; (n = input.read(buffer)) != -1;) {
                if (output.size() + n > 8192) throw new IOException("KIRA manifest too large");
                output.write(buffer, 0, n);
            }
            return new JSONObject(new String(output.toByteArray(), StandardCharsets.UTF_8));
        }
    }
}
