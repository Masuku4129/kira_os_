package org.kiraos.terminal;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.channels.FileChannel;
import java.nio.channels.FileLock;
import java.nio.channels.OverlappingFileLockException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;

/** Direct process pipes, no shell. Owner must explicitly close the transport. */
public final class LocalGuestProcess implements GuestTerminalSession.Transport {
    private static final int DIAGNOSTIC_BYTES = 4096;
    private final Process child;
    private final AtomicBoolean closed = new AtomicBoolean();
    private final byte[] stderrTail = new byte[DIAGNOSTIC_BYTES];
    private int stderrCount;
    private int stderrNext;

    public static LocalGuestProcess open(Path nativeLibraryDir, Path guestDir) throws IOException {
        Path runner = regularChild(nativeLibraryDir, "libkira_runner.so");
        if (!Files.isExecutable(runner)) throw new IOException("Packaged runner is not executable");
        Path kernel = regularChild(guestDir, "kira-arm64.img");
        Path disk = regularChild(guestDir, "kira-arm64.disk");
        if (!Files.isWritable(disk) || Files.isSameFile(kernel, disk)) {
            throw new IOException("Private guest disk is not distinct and writable");
        }
        // Match KiraDiskTransfer.lockForGuest for the same canonical private directory.
        Path lockPath = disk.resolveSibling(".kira-disk.lock");
        FileChannel lockFile = FileChannel.open(lockPath, StandardOpenOption.CREATE,
                StandardOpenOption.WRITE, LinkOption.NOFOLLOW_LINKS);
        FileLock diskLock;
        try {
            diskLock = lockFile.tryLock();
        } catch (OverlappingFileLockException e) {
            lockFile.close();
            throw new IOException("Guest disk is already in use", e);
        } catch (IOException | RuntimeException e) {
            lockFile.close();
            throw e;
        }
        if (diskLock == null) {
            lockFile.close();
            throw new IOException("Guest disk is already in use");
        }
        Process process;
        try {
            process = new ProcessBuilder(runner.toString(), "--kernel", kernel.toString(),
                    "--disk", disk.toString(), "--memory-mib", "1024", "--smp", "2")
                    .directory(guestDir.toFile()).redirectErrorStream(false).start();
        } catch (IOException | RuntimeException e) {
            try { diskLock.release(); } finally { lockFile.close(); }
            throw e;
        }
        return new LocalGuestProcess(process, lockFile, diskLock);
    }

    private static Path regularChild(Path directory, String name) throws IOException {
        Path path = directory.toRealPath().resolve(name);
        if (!Files.isRegularFile(path, LinkOption.NOFOLLOW_LINKS) || Files.size(path) == 0) {
            throw new IOException("Missing or unusable local " + name);
        }
        return path;
    }

    private LocalGuestProcess(Process process, FileChannel lockFile, FileLock lock) {
        child = process;
        Thread drain = new Thread(this::drainStderr, "KIRA runner stderr");
        drain.setDaemon(true);
        drain.start();
        Thread reap = new Thread(() -> {
            boolean interrupted = false;
            for (;;) {
                try { child.waitFor(); break; }
                catch (InterruptedException e) { interrupted = true; }
            }
            try { lock.release(); } catch (IOException ignored) { /* close also releases it */ }
            try { lockFile.close(); } catch (IOException ignored) { /* no retry on a closed handle */ }
            if (interrupted) Thread.currentThread().interrupt();
        }, "KIRA runner reap");
        reap.setDaemon(true);
        reap.start();
    }

    private void drainStderr() {
        try (InputStream stream = child.getErrorStream()) {
            byte[] buf = new byte[1024];
            for (int n; (n = stream.read(buf)) >= 0;) {
                synchronized (stderrTail) {
                    for (int i = 0; i < n; i++) {
                        stderrTail[stderrNext] = buf[i];
                        stderrNext = (stderrNext + 1) % stderrTail.length;
                    }
                    stderrCount = Math.min(stderrCount + n, stderrTail.length);
                }
            }
        } catch (IOException ignored) { /* shutting down can interrupt the diagnostic pipe */ }
    }

    /** Bounded diagnostics; these bytes are never fed to the serial terminal. */
    public String diagnostics() {
        synchronized (stderrTail) {
            byte[] ordered = new byte[stderrCount];
            int start = (stderrNext + stderrTail.length - stderrCount) % stderrTail.length;
            for (int i = 0; i < ordered.length; i++) {
                ordered[i] = stderrTail[(start + i) % stderrTail.length];
            }
            return new String(ordered, StandardCharsets.UTF_8);
        }
    }

    @Override public InputStream stdout() { return child.getInputStream(); }
    @Override public OutputStream stdin() { return child.getOutputStream(); }

    @Override public Integer exitCode() {
        try { return child.exitValue(); }
        catch (IllegalThreadStateException running) { return null; }
    }

    @Override public void close() throws IOException {
        if (!closed.compareAndSet(false, true)) return;
        try {
            // Kill before closing Java pipes so a blocked write cannot hold up termination.
            if (child.isAlive()) child.destroy();
            if (!child.waitFor(1500, TimeUnit.MILLISECONDS)) {
                child.destroyForcibly();
                if (!child.waitFor(1500, TimeUnit.MILLISECONDS)) {
                    throw new IOException("Local guest runner did not exit");
                }
            }
        } catch (InterruptedException e) {
            child.destroyForcibly();
            Thread.currentThread().interrupt();
            throw new IOException("Interrupted while stopping local guest runner", e);
        } finally {
            // With a still-live child, let the reaper retain the disk lock until actual exit.
            if (!child.isAlive()) {
                try { stdin().close(); }
                finally { stdout().close(); }
            }
        }
    }
}
