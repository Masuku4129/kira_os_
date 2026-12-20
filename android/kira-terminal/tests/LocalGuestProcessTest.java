package org.kiraos.terminal;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.Comparator;
import java.util.concurrent.TimeUnit;
import java.util.stream.Stream;

/** Host child proves process pipes and cleanup, not guest boot. */
public final class LocalGuestProcessTest {
    private static void require(boolean ok, String detail) {
        if (!ok) throw new AssertionError(detail);
    }

    private static void waitFor(java.util.function.BooleanSupplier ready, String detail)
            throws InterruptedException {
        long end = System.nanoTime() + TimeUnit.SECONDS.toNanos(5);
        while (!ready.getAsBoolean() && System.nanoTime() < end) Thread.sleep(10);
        require(ready.getAsBoolean(), detail);
    }

    public static void main(String[] args) throws Exception {
        Path workspace = Files.createTempDirectory("forge local ");
        try {
            Path nativeDir = Files.createDirectory(workspace.resolve("native dir"));
            Path guest = Files.createDirectory(workspace.resolve("guest with spaces"));
            Path runner = nativeDir.resolve("libkira_runner.so");
            Path disk = Files.write(guest.resolve("kira-arm64.disk"), new byte[] {1, 2, 3});
            Files.write(guest.resolve("kira-arm64.img"), new byte[] {0x4b});
            try {
                LocalGuestProcess.open(nativeDir, guest);
                throw new AssertionError("missing runner allowed");
            } catch (IOException expected) { /* fail closed */ }
            // Only the disposable test runner is a script; production starts a fixed executable.
            Files.writeString(runner, "#!/usr/bin/python3\n"
                    + "import os,sys\n"
                    + "assert sys.argv[1:] == ['--kernel',os.path.join(os.getcwd(),'kira-arm64.img'),"
                    + "'--disk',os.path.join(os.getcwd(),'kira-arm64.disk'),'--memory-mib','1024','--smp','2']\n"
                    + "sys.stderr.buffer.write(b'x' * 131072 + b'END'); sys.stderr.flush()\n"
                    + "data=sys.stdin.buffer.read(4);sys.stdout.buffer.write(data);sys.stdout.flush()\n"
                    + "sys.exit(7)\n");
            require(runner.toFile().setExecutable(true), "test runner chmod");
            byte[] binary = {(byte) 0xf0, (byte) 0x9f, 0, '\r'};
            try (LocalGuestProcess p = LocalGuestProcess.open(nativeDir, guest)) {
                require(p.exitCode() == null, "premature exit");
                try {
                    LocalGuestProcess.open(nativeDir, guest);
                    throw new AssertionError("concurrent disk open allowed");
                } catch (IOException expected) { /* disk remains held */ }
                p.stdin().write(binary);
                p.stdin().flush();
                require(Arrays.equals(binary, p.stdout().readAllBytes()), "serial forwarding changed bytes");
                waitFor(() -> Integer.valueOf(7).equals(p.exitCode()), "wrong exit");
                waitFor(() -> p.diagnostics().endsWith("END"), "stderr not drained");
                require(p.diagnostics().getBytes(StandardCharsets.UTF_8).length == 4096,
                        "stderr tail did not remain bounded");
            }
            Files.writeString(runner, "#!/usr/bin/python3\n"
                    + "import sys\nsys.stdout.buffer.write(b'R');sys.stdout.flush()\nsys.stdin.read()\n");
            // Process exit releases the lease asynchronously; retry only ordinary reacquisition.
            LocalGuestProcess restart = null;
            long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(5);
            while (restart == null && System.nanoTime() < deadline) {
                try { restart = LocalGuestProcess.open(nativeDir, guest); }
                catch (IOException busy) { Thread.sleep(10); }
            }
            require(restart != null, "disk lease was not released");
            try {
                require(restart.stdout().read() == 'R', "disposable child failed to start");
            } finally { restart.close(); }
            require(restart.exitCode() != null, "stop did not reap child");
            require(Arrays.equals(Files.readAllBytes(disk), new byte[] {1, 2, 3}), "disk overwritten");
            System.out.println("Forge direct child stdin/stdout, bounded stderr, lock, exit and stop: PASS");
        } finally {
            try (Stream<Path> paths = Files.walk(workspace)) {
                for (Path path : (Iterable<Path>) paths.sorted(Comparator.reverseOrder())::iterator) {
                    Files.delete(path);
                }
            }
        }
    }
}
