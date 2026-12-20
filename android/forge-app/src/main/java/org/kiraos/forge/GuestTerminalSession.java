package org.kiraos.forge;

import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.atomic.AtomicBoolean;

/** Keeps one local guest serial connection independent of an Activity instance. */
public final class GuestTerminalSession implements AutoCloseable {
    public interface Transport extends AutoCloseable {
        InputStream stdout();
        OutputStream stdin();
        /** Nonblocking result after stdout reaches EOF, or null if not yet available. */
        Integer exitCode();
        /** Close streams and request termination; must unblock reads and writes. */
        @Override void close() throws IOException;
    }

    @FunctionalInterface
    public interface Opener {
        Transport open() throws IOException;
    }

    private final SerialTranscript transcript = new SerialTranscript();
    private final ArrayBlockingQueue<byte[]> pending = new ArrayBlockingQueue<>(8);
    private final AtomicBoolean closed = new AtomicBoolean();
    private volatile Transport transport;
    private volatile String status = "Starting local guest";
    private final Thread reader;
    private final Thread writer;

    public GuestTerminalSession(Opener opener) {
        reader = new Thread(() -> runReader(opener), "Forge serial reader");
        writer = new Thread(this::runWriter, "Forge serial writer");
        reader.start();
    }

    private void runReader(Opener opener) {
        try {
            Transport opened = opener.open();
            synchronized (this) {
                if (!closed.get()) {
                    transport = opened;
                    status = "Local KIRA console";
                    writer.start();
                }
            }
            if (transport != opened) { opened.close(); return; }
            InputStreamReader stream = new InputStreamReader(opened.stdout(), StandardCharsets.UTF_8);
            char[] chars = new char[1024];
            for (int n; !closed.get() && (n = stream.read(chars)) >= 0;) {
                if (n != 0) transcript.append(chars, n);
            }
            if (!closed.get()) {
                Integer exit = opened.exitCode();
                status = exit == null ? "Guest serial stream ended" : "Guest exited (" + exit + ")";
            }
        } catch (IOException | RuntimeException e) {
            if (!closed.get()) status = "Guest could not start or serial input failed";
        } finally {
            close();
        }
    }

    private void runWriter() {
        try {
            Transport opened = transport;
            if (opened == null) return;
            OutputStream stream = opened.stdin();
            while (!closed.get()) {
                stream.write(pending.take());
                stream.flush();
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        } catch (IOException | RuntimeException e) {
            if (!closed.get()) status = "Guest serial output failed";
            close();
        }
    }

    public synchronized boolean submit(String line) {
        return !closed.get() && transport != null && pending.offer(SerialTranscript.encodeLine(line));
    }

    public String snapshot() { return transcript.snapshot(); }
    public String status() { return status; }

    @Override public void close() {
        Transport opened;
        synchronized (this) {
            if (!closed.compareAndSet(false, true)) return;
            opened = transport;
            pending.clear();
            writer.interrupt();
            if (Thread.currentThread() != reader) reader.interrupt();
        }
        // Android UI and lifecycle callbacks must not wait on native shutdown.
        if (opened != null) {
            new Thread(() -> {
                try { opened.close(); }
                catch (IOException | RuntimeException ignored) { status = "Guest cleanup not confirmed"; }
            }, "Forge serial cleanup").start();
        }
    }
}
