package io.github.bbtagrecomp;

/** On-device importer and NSP inspector (libbbtagimport.so). */
final class Importer {
    static {
        System.loadLibrary("bbtagimport");
    }

    /**
     * Blocking: 0 when the shaders are ready in dataDir/spirv, else see error().
     * updateFd may be -1 when no update NSP is installed.
     */
    static native int run(int nspFd, String nspName, int updateFd, String updateName,
                          int[] dlcFds, String[] dlcNames, String[] dlcDirs, String importKey,
                          String keysPath, String titleKeysPath, String dataDir, String workDir, int jobs);

    /**
     * Inspects an NSP/XCI file with prod.keys / title.keys.
     * Returns String[5]: { kind, baseTidHex, updateTidHex, aocTidsCsv, bbtagBaseTidHex }, or null on error.
     */
    static native String[] inspect(int fd, String name, String keysPath, String titleKeysPath);

    /** {phase, done, total}: 1 opening the game, 2 extracting the shaders, 3 translating them, 4 finishing, 5 done. */
    static native int[] progress();

    static native String error();

    private Importer() {}
}
