package dev.nxnative.android;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.file.DirectoryIteratorException;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * The user's own Lossless.dll as a file: whether frame generation can use one, and where else on the storage it may lie (pure Java: dm/tools/tests/test_android_lsfgdll.py runs
 * it on the JVM). The host checks again when it loads it (lsfg_dll.c), but its library is only ever loaded in the game's process, so the launcher answers here: a Windows PE
 * image whose RCDATA resources hold every shader of the performance set as SPIR-V, the same rule. Only the headers, the resource tables and each shader's first word are read.
 */
final class LsfgDll {
    private LsfgDll() {}

    /** NOT_VULKAN: every shader the host needs is there, but not (all) as SPIR-V, the form Vulkan takes */
    enum State { OK, MISSING, UNREADABLE, NOT_DLL, NO_SHADERS, NOT_VULKAN }

    static final String NAME = "Lossless.dll";
    /** The folders searched after the known places, under the shared storage ("" is its top folder): each one's own entries, and the folders in it named like Lossless Scaling */
    static final List<String> FOLDERS = List.of("Download", "Documents", "Documents/Emulation", "Documents/Emulation/bios", "Switch2", "");
    /** At most this many entries of a folder are looked at, and this many folders inside it: a search, never a scan of the storage */
    static final int MAX_ENTRIES = 2000, MAX_SUBFOLDERS = 8;

    /** The resource IDs the host loads (lsfg.h: 255, 256 and 280 to 302, each from its half-float twin, ID + 49) */
    private static final int TWIN = 49;
    private static boolean wanted(long id) { long i = id - TWIN; return i == 255 || i == 256 || i >= 280 && i <= 302; }
    private static final int WANTED = 25;

    // ---- Is it one the host can use ----

    private static final Map<String, State> known = new HashMap<>();

    /** {@link #check}, remembered by path, size and time (the settings ask at every return to them) */
    static State checked(File f) {
        String k = f.getPath() + "|" + f.length() + "|" + f.lastModified();
        synchronized (known) { State s = known.get(k); if (s != null) return s; }
        State s = check(f);
        if (s == State.MISSING || s == State.UNREADABLE) return s;   // may be another answer the next time
        synchronized (known) { if (known.size() > 64) known.clear(); known.put(k, s); }
        return s;
    }

    static State check(File f) {
        try {
            if (!f.isFile()) return State.MISSING;
            try (RandomAccessFile in = new RandomAccessFile(f, "r")) { return parse(new Img(in)); }
        } catch (IOException | SecurityException e) {
            return State.UNREADABLE;
        }
    }

    /** Little-endian reads anywhere in the file through one small buffer; -1 past its end */
    private static final class Img {
        private final RandomAccessFile f;
        private final long n;
        private final byte[] page = new byte[8192];
        private long at;
        private int have;

        Img(RandomAccessFile f) throws IOException { this.f = f; n = f.length(); }

        private int u8(long off) throws IOException {
            if (off < at || off >= at + have) {
                at = off / page.length * page.length;
                have = (int) Math.min(page.length, n - at);
                f.seek(at);
                f.readFully(page, 0, have);
            }
            return page[(int) (off - at)] & 0xff;
        }

        int u16(long off) throws IOException { return off < 0 || off + 2 > n ? -1 : u8(off) | u8(off + 1) << 8; }
        long u32(long off) throws IOException { return off < 0 || off + 4 > n ? -1 : u16(off) | (long) u16(off + 2) << 16; }
    }

    private static final long SUBFOLDER = 0x80000000L;

    private static State parse(Img im) throws IOException {
        long pe = im.u16(0) == 0x5A4D ? im.u32(0x3C) : -1;   // "MZ", then "PE\0\0"
        if (pe < 0 || im.u32(pe) != 0x4550) return State.NOT_DLL;
        long coff = pe + 4, opt = coff + 20;
        int magic = im.u16(opt), sections = im.u16(coff + 2), optSize = im.u16(coff + 16);
        if (magic != 0x10B && magic != 0x20B || sections < 0 || optSize < 0) return State.NOT_DLL;
        long[][] sec = new long[Math.min(sections, 96)][];
        for (int i = 0; i < sec.length; i++) {
            long o = opt + optSize + i * 40L;
            sec[i] = new long[] {im.u32(o + 8), im.u32(o + 12), im.u32(o + 16), im.u32(o + 20)};   // virtual size, address, raw size, raw offset
            for (long v : sec[i]) if (v < 0) return State.NOT_DLL;
        }
        long rsrc = im.u32(opt + (magic == 0x10B ? 96 : 112) + 2 * 8);   // the data directory's third entry: the resources
        if (rsrc <= 0) return State.NO_SHADERS;
        long base = offset(sec, rsrc);
        if (base < 0) return State.NOT_DLL;
        java.util.Set<Long> found = new java.util.HashSet<>(), other = new java.util.HashSet<>();   // the wanted ones: as SPIR-V, and as anything else
        for (long[] type : entries(im, base)) {
            if (type[0] != 10 || (type[1] & SUBFOLDER) == 0) continue;   // RT_RCDATA
            for (long[] name : entries(im, base + (type[1] & ~SUBFOLDER))) {
                if (!wanted(name[0]) || (name[1] & SUBFOLDER) == 0 || found.contains(name[0])) continue;
                for (long[] lang : entries(im, base + (name[1] & ~SUBFOLDER))) {
                    if ((lang[1] & SUBFOLDER) != 0) continue;
                    long leaf = base + lang[1], rva = im.u32(leaf), size = im.u32(leaf + 4);
                    long at = rva < 0 || size <= 0 ? -1 : offset(sec, rva);
                    if (at < 0 || at + size > im.n) continue;
                    if (size >= 20 && size % 4 == 0 && im.u32(at) == 0x07230203L) found.add(name[0]);   // SPIR-V
                    else other.add(name[0]);
                    break;
                }
            }
        }
        if (found.size() == WANTED) return State.OK;
        other.addAll(found);
        return other.size() == WANTED ? State.NOT_VULKAN : State.NO_SHADERS;
    }

    /** A resource folder's entries as {ID or name offset, offset}; the ones past the file's end are left out */
    private static List<long[]> entries(Img im, long dir) throws IOException {
        int named = im.u16(dir + 12), ids = im.u16(dir + 14);
        List<long[]> out = new ArrayList<>();
        for (int i = 0; named >= 0 && ids >= 0 && i < Math.min(named + ids, 4096); i++) {
            long id = im.u32(dir + 16 + i * 8L), to = im.u32(dir + 20 + i * 8L);
            if (id < 0 || to < 0) break;
            out.add(new long[] {id, to});
        }
        return out;
    }

    /** Where in the file a virtual address lies, -1 in no section */
    private static long offset(long[][] sec, long rva) {
        for (long[] s : sec) if (rva >= s[1] && rva - s[1] < Math.max(s[0], s[2])) return s[3] + rva - s[1];
        return -1;
    }

    // ---- Where else it may lie ----

    /** The files named Lossless.dll, in any letter case, in {@link #FOLDERS} under storage and in the folders there named like Lossless Scaling, in that order; not checked */
    static List<File> search(File storage) {
        List<File> out = new ArrayList<>();
        for (String p : FOLDERS) look(p.isEmpty() ? storage : new File(storage, p), true, out);
        return out;
    }

    private static void look(File dir, boolean inside, List<File> out) {
        List<File> folders = new ArrayList<>();
        try (DirectoryStream<Path> d = Files.newDirectoryStream(dir.toPath())) {
            int n = 0;
            for (Path p : d) {
                if (++n > MAX_ENTRIES) break;
                String name = p.getFileName().toString();
                if (name.equalsIgnoreCase(NAME)) out.add(p.toFile());
                else if (inside && folders.size() < MAX_SUBFOLDERS && folderName(name)) folders.add(p.toFile());
            }
        } catch (IOException | DirectoryIteratorException | SecurityException e) {
            // no such folder, or not one this app may read: nothing in it
        }
        Collections.sort(folders);
        for (File f : folders) look(f, false, out);
    }

    /** "Lossless Scaling", "lossless_scaling 3.2", "LSFG" ... */
    static boolean folderName(String name) {
        String s = name.toLowerCase(Locale.ROOT);
        return s.contains("lossless") || s.contains("lsfg");
    }
}
