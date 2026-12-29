package org.kiraos.terminal.storage;

import java.io.EOFException;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;
import java.nio.channels.FileLock;
import java.nio.channels.OverlappingFileLockException;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.util.zip.CRC32;

/** KiraFS transfer for a caller-owned app-private directory and user-selected streams. */
public final class KiraDiskTransfer {
    public static final String DISK_NAME = "kira-arm64.disk";
    private static final String LOCK_NAME = ".kira-disk.lock";
    private static final int SECTOR = 512;
    private static final int BLOCK = 4096;
    private static final long SUPER_OFFSET = 16L * SECTOR;
    private static final int INODES_PER_BLOCK = 32;
    private static final int MAX_EXTENTS = 32;
    private static final long MAGIC = 0x3130534652494B4BL;

    private KiraDiskTransfer() {}

    public enum ImportResult {
        COMMITTED_DIRECTORY_SYNCED, COMMITTED_DIRECTORY_SYNC_UNCONFIRMED
    }

    /** The VM must retain this same lease until its disk is completely closed. */
    public static final class GuestLease implements AutoCloseable {
        private final FileChannel channel;
        private final FileLock lock;

        private GuestLease(FileChannel channel, FileLock lock) {
            this.channel = channel;
            this.lock = lock;
        }

        @Override public void close() throws IOException {
            try { lock.close(); } finally { channel.close(); }
        }
    }

    /** The caller must pass a private directory and never remove the sidecar lock file. */
    public static GuestLease lockForGuest(Path appPrivateDir) throws IOException {
        return acquire(appPrivateDir.toRealPath());
    }

    private static GuestLease acquire(Path dir) throws IOException {
        FileChannel channel = FileChannel.open(dir.resolve(LOCK_NAME),
                StandardOpenOption.CREATE, StandardOpenOption.WRITE, LinkOption.NOFOLLOW_LINKS);
        try {
            FileLock lock;
            try {
                lock = channel.tryLock();
            } catch (OverlappingFileLockException e) {
                throw new IOException("KIRA disk is busy", e);
            }
            if (lock == null) throw new IOException("KIRA disk is busy");
            return new GuestLease(channel, lock);
        } catch (IOException | RuntimeException e) {
            try { channel.close(); } catch (IOException closeError) { e.addSuppressed(closeError); }
            throw e;
        }
    }

    /** Copy, validate and atomically replace; the caller owns the source stream. */
    public static ImportResult importImage(Path appPrivateDir, InputStream source, long maxBytes)
            throws IOException {
        validateLimit(maxBytes);
        Path dir = appPrivateDir.toRealPath();
        try (GuestLease ignored = acquire(dir)) {
            Path disk = dir.resolve(DISK_NAME);
            if (Files.exists(disk, LinkOption.NOFOLLOW_LINKS)
                    && !Files.isRegularFile(disk, LinkOption.NOFOLLOW_LINKS)) {
                throw new IOException("KIRA destination is not a regular file");
            }
            Path stage = Files.createTempFile(dir, ".kira-import-", ".tmp");
            try {
                try (FileChannel output = FileChannel.open(stage, StandardOpenOption.WRITE,
                        LinkOption.NOFOLLOW_LINKS)) {
                    byte[] data = new byte[64 * 1024];
                    long copied = 0;
                    for (;;) {
                        int n = source.read(data);
                        if (n < 0) break;
                        if (n == 0) {
                            int one = source.read();
                            if (one < 0) break;
                            data[0] = (byte) one;
                            n = 1;
                        }
                        if (n > maxBytes - copied) throw invalid("disk exceeds configured limit");
                        ByteBuffer bytes = ByteBuffer.wrap(data, 0, n);
                        while (bytes.hasRemaining()) output.write(bytes);
                        copied += n;
                    }
                    output.force(true);
                }
                try (FileChannel input = openReadOnly(stage)) {
                    inspect(input, maxBytes);
                }
                // Refuse to fall back to a non-atomic move.
                Files.move(stage, disk, StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
                stage = null;
                return forceDirectory(dir) ? ImportResult.COMMITTED_DIRECTORY_SYNCED
                        : ImportResult.COMMITTED_DIRECTORY_SYNC_UNCONFIRMED;
            } finally {
                if (stage != null) Files.deleteIfExists(stage);
            }
        }
    }

    /** Export a stopped disk snapshot; the caller owns and closes the destination stream. */
    public static long exportImage(Path appPrivateDir, OutputStream destination, long maxBytes)
            throws IOException {
        validateLimit(maxBytes);
        Path dir = appPrivateDir.toRealPath();
        try (GuestLease ignored = acquire(dir);
             FileChannel input = openReadOnly(dir.resolve(DISK_NAME))) {
            long length = inspect(input, maxBytes);
            byte[] data = new byte[64 * 1024];
            for (long copied = 0; copied < length;) {
                int n = (int) Math.min(data.length, length - copied);
                ByteBuffer chunk = ByteBuffer.wrap(data, 0, n);
                readFully(input, chunk, copied);
                destination.write(data, 0, n);
                copied += n;
            }
            destination.flush();
            return length;
        }
    }

    /** Structural superblock validation only, with no mount, repair, upgrade or writes. */
    public static long checkImage(Path image, long maxBytes) throws IOException {
        validateLimit(maxBytes);
        try (FileChannel input = openReadOnly(image)) {
            return inspect(input, maxBytes);
        }
    }

    private static FileChannel openReadOnly(Path image) throws IOException {
        if (!Files.isRegularFile(image, LinkOption.NOFOLLOW_LINKS)) {
            throw invalid("not a regular disk file");
        }
        return FileChannel.open(image, StandardOpenOption.READ, LinkOption.NOFOLLOW_LINKS);
    }

    private static void validateLimit(long maxBytes) {
        if (maxBytes < SUPER_OFFSET + 8L * BLOCK) {
            throw new IllegalArgumentException("limit cannot accommodate a KiraFS image");
        }
    }

    private static long inspect(FileChannel input, long maxBytes) throws IOException {
        long size = input.size();
        if (size > maxBytes || size < SUPER_OFFSET + 8L * BLOCK || size % SECTOR != 0) {
            throw invalid("raw image size is invalid or exceeds configured limit");
        }
        ByteBuffer header = ByteBuffer.allocate(SECTOR).order(ByteOrder.LITTLE_ENDIAN);
        readFully(input, header, SUPER_OFFSET);
        verifySuperblock(header, size);
        return size;
    }

    // Same little-endian v1/v2 superblock constraints as kfs.c:read_super.
    static void verifySuperblock(ByteBuffer header, long size) throws IOException {
        CRC32 crc = new CRC32();
        crc.update(header.array(), 0, SECTOR - Integer.BYTES);
        if (header.getLong(0) != MAGIC || crc.getValue() != unsigned(header, 508)) {
            throw invalid("superblock magic or CRC does not match");
        }
        long version = unsigned(header, 8);
        long total = unsigned(header, 16);
        long inodeCount = unsigned(header, 20);
        long inodeStart = unsigned(header, 24);
        long dataStart = unsigned(header, 28);
        long count = version == 1 ? 1 : unsigned(header, 32);
        if ((version != 1 && version != 2) || unsigned(header, 12) != BLOCK || total < 8
                || inodeStart != 1 || count < 1 || count > MAX_EXTENTS
                || dataStart >= total || total > (size - SUPER_OFFSET) / BLOCK) {
            throw invalid("superblock geometry is invalid");
        }
        long[] starts = new long[(int) count];
        long[] ends = new long[(int) count];
        long sum = 0;
        for (int i = 0; i < count; i++) {
            long start = version == 1 ? inodeStart : unsigned(header, 36 + i * 8);
            long slots = version == 1 ? inodeCount : unsigned(header, 40 + i * 8);
            long length = slots / INODES_PER_BLOCK;
            if (slots == 0 || slots % INODES_PER_BLOCK != 0
                    || start < (i == 0 ? 1 : dataStart) || start + length > total
                    || (i == 0 && (start != 1 || dataStart != 1 + length))) {
                throw invalid("inode extent does not fit disk geometry");
            }
            starts[i] = start;
            ends[i] = start + length;
            for (int j = 0; j < i; j++) {
                if (start < ends[j] && starts[j] < ends[i]) {
                    throw invalid("inode extents overlap");
                }
            }
            sum += slots;
            if (sum > Integer.MAX_VALUE) throw invalid("inode count exceeds supported format");
        }
        if (sum != inodeCount) throw invalid("inode count does not match extents");
    }

    private static long unsigned(ByteBuffer header, int pos) {
        return Integer.toUnsignedLong(header.getInt(pos));
    }

    private static void readFully(FileChannel input, ByteBuffer out, long offset) throws IOException {
        while (out.hasRemaining()) {
            int n = input.read(out, offset + out.position());
            if (n <= 0) throw new EOFException("KIRA disk is truncated or unreadable");
        }
    }

    private static IOException invalid(String detail) {
        return new IOException("Invalid KiraFS image: " + detail);
    }

    private static boolean forceDirectory(Path dir) {
        try (FileChannel directory = FileChannel.open(dir, StandardOpenOption.READ)) {
            directory.force(true);
            return true;
        } catch (IOException | UnsupportedOperationException | SecurityException e) {
            // The atomic move already committed. Never report that the old disk was preserved.
            return false;
        }
    }
}
