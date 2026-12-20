package dev.kira.forge.storage;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.FilterInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.zip.CRC32;
import java.util.stream.Stream;

final class KiraDiskTransferTest {
    private static final long LIMIT = 16L << 20;
    private static final int SUPER = 8192;

    private interface IO { void run() throws IOException; }

    private static void expect(boolean ok, String detail) {
        if (!ok) throw new AssertionError(detail);
    }

    private static void rejected(String detail, IO test) throws IOException {
        try {
            test.run();
        } catch (IOException expected) {
            return;
        }
        throw new AssertionError("did not reject: " + detail);
    }

    private static void noStages(Path privateDir) throws IOException {
        try (Stream<Path> files = Files.list(privateDir)) {
            expect(files.noneMatch(p -> p.getFileName().toString().startsWith(".kira-import-")),
                    "import staging file left over");
        }
    }

    private static void checkIntact(Path disk, byte[] original) throws IOException {
        expect(Arrays.equals(Files.readAllBytes(disk), original), "previous disk changed on rejection");
        noStages(disk.getParent());
    }

    static void run(Path realFixture, Path replacementFixture, Path workDir)
            throws IOException {
        byte[] fixture = Files.readAllBytes(realFixture);
        byte[] replacement = Files.readAllBytes(replacementFixture);
        expect(!Arrays.equals(fixture, replacement), "distinct real fixtures required");
        expect(KiraDiskTransfer.checkImage(realFixture, LIMIT) == fixture.length, "real KiraFS header");
        Path disk = workDir.resolve(KiraDiskTransfer.DISK_NAME);
        KiraDiskTransfer.ImportResult first = KiraDiskTransfer.importImage(
                workDir, new ByteArrayInputStream(fixture), LIMIT);
        checkIntact(disk, fixture);

        byte[] badCrc = fixture.clone();
        badCrc[SUPER + 508] ^= 1;
        rejected("bad CRC", () -> KiraDiskTransfer.importImage(workDir,
                new ByteArrayInputStream(badCrc), LIMIT));
        checkIntact(disk, fixture);

        byte[] tooBigOnDisk = fixture.clone();
        ByteBuffer header = ByteBuffer.wrap(tooBigOnDisk).order(ByteOrder.LITTLE_ENDIAN);
        header.putInt(SUPER + 16, Integer.MAX_VALUE);
        CRC32 crc = new CRC32();
        crc.update(tooBigOnDisk, SUPER, 508);
        header.putInt(SUPER + 508, (int) crc.getValue());
        rejected("claimed volume longer than disk", () -> KiraDiskTransfer.importImage(workDir,
                new ByteArrayInputStream(tooBigOnDisk), LIMIT));
        checkIntact(disk, fixture);

        rejected("copy beyond cap", () -> KiraDiskTransfer.importImage(workDir,
                new ByteArrayInputStream(fixture), fixture.length - 1));
        checkIntact(disk, fixture);

        InputStream interrupted = new FilterInputStream(new ByteArrayInputStream(replacement)) {
            private boolean readOnce;
            @Override public int read(byte[] b, int off, int len) throws IOException {
                if (readOnce) throw new IOException("fixture stream stops");
                readOnce = true;
                return super.read(b, off, Math.min(len, 512));
            }
        };
        rejected("failure after partial copy", () -> KiraDiskTransfer.importImage(
                workDir, interrupted, LIMIT));
        checkIntact(disk, fixture);

        try (KiraDiskTransfer.GuestLease guest = KiraDiskTransfer.lockForGuest(workDir)) {
            rejected("import while guest locked", () -> KiraDiskTransfer.importImage(
                    workDir, new ByteArrayInputStream(replacement), LIMIT));
            rejected("export while guest locked", () -> KiraDiskTransfer.exportImage(
                    workDir, new ByteArrayOutputStream(), LIMIT));
        }
        checkIntact(disk, fixture);

        KiraDiskTransfer.ImportResult second = KiraDiskTransfer.importImage(
                workDir, new ByteArrayInputStream(replacement), LIMIT);
        checkIntact(disk, replacement);
        ByteArrayOutputStream output = new ByteArrayOutputStream();
        expect(KiraDiskTransfer.exportImage(workDir, output, LIMIT) == replacement.length, "export length");
        expect(Arrays.equals(output.toByteArray(), replacement), "export bytes");
        expect(Arrays.equals(Files.readAllBytes(realFixture), fixture), "source fixture changed");
        expect(Arrays.equals(Files.readAllBytes(replacementFixture), replacement), "replacement source changed");
        System.out.println("KiraFS transfer PASS: real v2 copies, replacement, CRC/geometry/size,"
                + " failed stream, guest lock, export; sync=" + first + "," + second);
    }

    public static void main(String[] args) throws IOException {
        run(Path.of(args[0]), Path.of(args[1]), Path.of(args[2]));
    }
}
