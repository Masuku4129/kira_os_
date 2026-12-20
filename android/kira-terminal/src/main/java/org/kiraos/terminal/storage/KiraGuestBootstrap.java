package org.kiraos.terminal.storage;

import java.io.EOFException;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.nio.channels.FileLock;
import java.nio.channels.OverlappingFileLockException;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.NoSuchFileException;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.BasicFileAttributes;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Objects;

/** Publish a checked guest pair before the launcher or disk transfer accesses guest/. */
public final class KiraGuestBootstrap {
    public static final String DIRECTORY_NAME = "guest";
    public static final String KERNEL_NAME = "kira-arm64.img";
    private static final String INIT_LOCK = ".kira-guest-init.lock";

    private KiraGuestBootstrap() {}

    public enum Result { EXISTING, CREATED_SYNCED, CREATED_SYNC_UNCONFIRMED }

    @FunctionalInterface
    public interface Source {
        InputStream open() throws IOException;
    }

    /** Metadata from the trusted, independently verified build manifest, never the source stream. */
    public static final class Asset {
        private final long length;
        private final byte[] sha;
        private final Source source;
        public Asset(long length, String sha256, Source source) {
            if (length <= 0 || !sha256.matches("[0-9a-f]{64}")) {
                throw new IllegalArgumentException("Invalid guest asset length or SHA-256");
            }
            this.length = length;
            this.sha = new byte[32];
            for (int i = 0; i < sha.length; i++) {
                this.sha[i] = (byte) Integer.parseInt(sha256.substring(i * 2, i * 2 + 2), 16);
            }
            this.source = Objects.requireNonNull(source);
        }
    }

    /**
     * Caller supplies existing app-private filesDir, where all initializers use the same lock.
     * Workers must not precreate guest/ or edit the kernel. A partial existing guest requires recovery.
     */
    public static synchronized Result prepare(Path filesDir, Asset kernel, Asset seedDisk) throws IOException {
        Path parent = filesDir.toRealPath();
        try (FileChannel lockChannel = FileChannel.open(parent.resolve(INIT_LOCK),
                StandardOpenOption.CREATE, StandardOpenOption.WRITE, LinkOption.NOFOLLOW_LINKS);
             FileLock lease = claim(lockChannel)) {
            Path guest = parent.resolve(DIRECTORY_NAME);
            if (existing(guest, kernel)) return Result.EXISTING;

            Path stage = Files.createTempDirectory(parent, ".kira-guest-stage-");
            try {
                write(stage.resolve(KERNEL_NAME), kernel);
                Path disk = stage.resolve(KiraDiskTransfer.DISK_NAME);
                write(disk, seedDisk);
                KiraDiskTransfer.checkImage(disk, seedDisk.length);
                boolean stageSynced = forceDirectory(stage);
                // No non-atomic fallback; the target is absent under the initializer lease.
                // No cooperative writer creates a target except through this method.
                Files.move(stage, guest, StandardCopyOption.ATOMIC_MOVE);
                stage = null;
                boolean parentSynced = forceDirectory(parent);
                return stageSynced && parentSynced ? Result.CREATED_SYNCED
                        : Result.CREATED_SYNC_UNCONFIRMED;
            } finally {
                if (stage != null) {
                    Files.deleteIfExists(stage.resolve(KERNEL_NAME));
                    Files.deleteIfExists(stage.resolve(KiraDiskTransfer.DISK_NAME));
                    Files.deleteIfExists(stage);
                }
            }
        }
    }

    private static boolean existing(Path guest, Asset kernel) throws IOException {
        BasicFileAttributes attrs;
        try {
            attrs = Files.readAttributes(guest, BasicFileAttributes.class, LinkOption.NOFOLLOW_LINKS);
        } catch (NoSuchFileException e) {
            return false;
        }
        Path disk = guest.resolve(KiraDiskTransfer.DISK_NAME);
        Path kernelPath = guest.resolve(KERNEL_NAME);
        if (!attrs.isDirectory() || !Files.isRegularFile(kernelPath, LinkOption.NOFOLLOW_LINKS)
                || !Files.isRegularFile(disk, LinkOption.NOFOLLOW_LINKS)) {
            throw new IOException("Existing guest is incomplete; no automatic recovery");
        }
        try (InputStream input = Files.newInputStream(kernelPath, LinkOption.NOFOLLOW_LINKS)) {
            verify(input, null, kernel);
        }
        // The disk can change because of guest writes or imports. Do not read it, reseed it,
        // or require the original fingerprint while a cooperating VM may have it open.
        return true;
    }

    private static FileLock claim(FileChannel ch) throws IOException {
        try {
            FileLock lock = ch.tryLock();
            if (lock != null) return lock;
        } catch (OverlappingFileLockException e) {
            throw new IOException("Guest bootstrap is busy", e);
        }
        throw new IOException("Guest bootstrap is busy");
    }

    private static void write(Path path, Asset asset) throws IOException {
        try (InputStream in = asset.source.open();
             FileChannel ch = FileChannel.open(path, StandardOpenOption.CREATE_NEW,
                     StandardOpenOption.WRITE, LinkOption.NOFOLLOW_LINKS)) {
            verify(in, ch, asset);
            ch.force(true);
        }
    }

    private static void verify(InputStream in, FileChannel out, Asset asset) throws IOException {
        MessageDigest digest;
        try {
            digest = MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IOException("SHA-256 is not available", e);
        }
        byte[] bytes = new byte[64 * 1024];
        long left = asset.length;
        while (left != 0) {
            int read = in.read(bytes, 0, (int) Math.min(bytes.length, left));
            if (read < 0) throw new EOFException("Guest asset shorter than manifest");
            if (read == 0) {
                int one = in.read();
                if (one < 0) throw new EOFException("Guest asset shorter than manifest");
                bytes[0] = (byte) one;
                read = 1;
            }
            digest.update(bytes, 0, read);
            if (out != null) {
                ByteBuffer chunk = ByteBuffer.wrap(bytes, 0, read);
                while (chunk.hasRemaining()) out.write(chunk);
            }
            left -= read;
        }
        if (in.read() != -1) throw new IOException("Guest asset longer than manifest");
        if (!MessageDigest.isEqual(asset.sha, digest.digest())) {
            throw new IOException("Guest asset SHA-256 differs from manifest");
        }
    }

    private static boolean forceDirectory(Path dir) {
        try (FileChannel ch = FileChannel.open(dir, StandardOpenOption.READ)) {
            ch.force(true);
            return true;
        } catch (IOException | UnsupportedOperationException | SecurityException e) {
            return false;
        }
    }
}
