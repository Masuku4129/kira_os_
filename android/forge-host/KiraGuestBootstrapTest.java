package dev.kira.forge.storage;

import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Arrays;
import java.util.stream.Stream;

final class KiraGuestBootstrapTest {
    private static String sha(byte[] data) throws NoSuchAlgorithmException {
        StringBuilder out = new StringBuilder();
        for (byte b : MessageDigest.getInstance("SHA-256").digest(data)) {
            out.append(Character.forDigit((b & 255) >>> 4, 16));
            out.append(Character.forDigit(b & 15, 16));
        }
        return out.toString();
    }

    private static KiraGuestBootstrap.Asset asset(byte[] data) throws NoSuchAlgorithmException {
        return new KiraGuestBootstrap.Asset(data.length, sha(data), () -> new ByteArrayInputStream(data));
    }

    private static void expect(boolean good, String message) {
        if (!good) throw new AssertionError(message);
    }

    private static void reject(Path base, KiraGuestBootstrap.Asset kernel, KiraGuestBootstrap.Asset disk)
            throws IOException {
        boolean failed = false;
        try {
            KiraGuestBootstrap.prepare(base, kernel, disk);
        } catch (IOException expected) {
            failed = true;
        }
        expect(failed, "invalid state must fail");
        try (Stream<Path> paths = Files.list(base)) {
            expect(paths.noneMatch(p -> p.getFileName().toString().startsWith(".kira-guest-stage-")),
                    "failed setup left its temporary directory");
        }
    }

    public static void main(String[] args) throws Exception {
        byte[] disk = Files.readAllBytes(Path.of(args[0]));
        byte[] modified = Files.readAllBytes(Path.of(args[1]));
        byte[] kernel = new byte[] {1, 3, 5, 7};
        KiraGuestBootstrap.Asset k = asset(kernel);
        KiraGuestBootstrap.Asset d = asset(disk);
        Path base = Path.of(args[2]);
        Path guest = base.resolve("guest");
        Path kernelPath = guest.resolve("kira-arm64.img");
        Path diskPath = guest.resolve("kira-arm64.disk");
        byte[] corrupt = disk.clone();
        corrupt[8192] ^= 1;
        reject(base, k, new KiraGuestBootstrap.Asset(disk.length, sha(disk),
                () -> new ByteArrayInputStream(corrupt)));
        reject(base, k, new KiraGuestBootstrap.Asset(disk.length, sha(disk),
                () -> new ByteArrayInputStream(corrupt, 0, corrupt.length - 1)));
        reject(base, k, new KiraGuestBootstrap.Asset(disk.length, sha(disk),
                () -> new ByteArrayInputStream(Arrays.copyOf(disk, disk.length + 1))));
        reject(base, k, asset(corrupt)); // Even a matching digest cannot attest to KiraFS format.
        reject(base, new KiraGuestBootstrap.Asset(kernel.length, sha(kernel), () -> new InputStream() {
            @Override public int read() throws IOException { throw new IOException("fixture read error"); }
        }), d);
        expect(!Files.exists(guest), "partial pair published");

        Files.createDirectory(guest);
        Files.write(diskPath, modified);
        reject(base, k, d);
        expect(!Files.exists(kernelPath), "partial existing pair modified");
        expect(Arrays.equals(modified, Files.readAllBytes(diskPath)), "existing guest disk modified");
        Files.delete(diskPath);
        Files.delete(guest);

        expect(KiraGuestBootstrap.prepare(base, k, d) != KiraGuestBootstrap.Result.EXISTING,
                "fresh pair was misclassified");
        expect(Arrays.equals(kernel, Files.readAllBytes(kernelPath)), "kernel bytes");
        expect(Arrays.equals(disk, Files.readAllBytes(diskPath)), "pristine disk bytes");

        try (KiraDiskTransfer.GuestLease lease = KiraDiskTransfer.lockForGuest(guest)) {
            Files.write(diskPath, modified);
            KiraGuestBootstrap.Asset unused = new KiraGuestBootstrap.Asset(disk.length, sha(disk),
                    () -> { throw new AssertionError("existing seed source reopened"); });
            expect(KiraGuestBootstrap.prepare(base, k, unused) == KiraGuestBootstrap.Result.EXISTING,
                    "existing mutable disk was not reused");
            expect(Arrays.equals(modified, Files.readAllBytes(diskPath)), "existing mutable disk was replaced");
            Files.write(kernelPath, new byte[] {1, 3, 5, 8});
            reject(base, k, unused);
            expect(Arrays.equals(modified, Files.readAllBytes(diskPath)), "kernel error changed existing disk");
        }
        System.out.println("Forge guest bootstrap PASS: exact copy, malformed/short/long streams,"
                + " failed read, structural disk validation, incomplete existing pair and mutable-disk reuse");
    }
}
