package io.github.avatarrecomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.Icon;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.provider.Settings;
import android.system.Os;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.FileWriter;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * The home screen in front of the game (a NativeActivity, libavatar.so): checks for the player's data in Internal
 * storage/Avatar Legends, shows options, allows on-device shader compilation directly from the NSP/XCI
 * (plus optional Update and DLC NSPs, zero PC required), and writes config.txt.
 */
public class Launcher extends Activity {
    static final String DATA = "Avatar Legends";
    static final int PICK_GAME = 1, PICK_KEYS = 2, PREPARE = 3, PICK_DRIVER = 4, PICK_ICON = 5,
            PICK_UPDATE = 6, PICK_DLC = 7;
    static final long MAX_COPY_DLC_BYTES = 64L * 1024L * 1024L;

    static final class SafDlc {
        final String uri, name, tids;
        SafDlc(String uri, String name, String tids) {
            this.uri = uri;
            this.name = name;
            this.tids = tids;
        }
    }

    static final class Option {
        final String key, es, en;
        final String[] values, labelsEs, labelsEn;
        int pick;

        Option(String key, String es, String en, String[] values, String[] labelsEs, String[] labelsEn, int pick) {
            this.key = key;
            this.es = es;
            this.en = en;
            this.values = values;
            this.labelsEs = labelsEs;
            this.labelsEn = labelsEn;
            this.pick = pick;
        }
    }

    public static boolean isSpanish() {
        return Locale.getDefault().getLanguage().equals("es");
    }

    final boolean es = isSpanish();
    final List<Option> options = new ArrayList<>();
    final Map<String, String> config = new LinkedHashMap<>();
    TextView status;
    TextView updateLabel, dlcLabel;
    Button frameStepBtn;
    Button play;

    String t(String spanish, String english) { return es ? spanish : english; }

    static File dataDir() { return new File(Environment.getExternalStorageDirectory(), DATA); }

    static final class Api30Helper {
        static boolean isExternalStorageManager() {
            return Environment.isExternalStorageManager();
        }
    }

    boolean hasAccess() {
        if (Build.VERSION.SDK_INT < 30) {
            return checkSelfPermission(android.Manifest.permission.WRITE_EXTERNAL_STORAGE) == android.content.pm.PackageManager.PERMISSION_GRANTED;
        }
        return Api30Helper.isExternalStorageManager();
    }

    SharedPreferences prefs() { return getSharedPreferences("game", MODE_PRIVATE); }
    String gameUri() { return prefs().getString("uri", null); }
    String gameName() { return prefs().getString("name", ""); }
    String baseTid() { return prefs().getString("base_tid", ""); }
    String updateUri() { return prefs().getString("update_uri", null); }
    String updateName() { return prefs().getString("update_name", ""); }
    String updateTid() { return prefs().getString("update_tid", ""); }

    static File keysFile(Context c, String name) { return new File(new File(c.getFilesDir(), "keys"), name); }
    boolean hasKeys() { return keysFile(this, "prod.keys").length() > 0; }

    File internalDlcDir() {
        File d = new File(getFilesDir(), "dlc");
        if (!d.exists()) d.mkdirs();
        return d;
    }

    File externalDlcDir() { return new File(dataDir(), "dlc"); }

    static boolean isContainerName(String name) {
        if (name == null) return false;
        String l = name.toLowerCase(Locale.ROOT);
        return l.endsWith(".nsp") || l.endsWith(".xci");
    }

    static List<File> listDirDlcs(File dir) {
        List<File> out = new ArrayList<>();
        if (dir == null || !dir.isDirectory()) return out;
        File[] files = dir.listFiles();
        if (files == null) return out;
        Arrays.sort(files, new Comparator<File>() {
            @Override
            public int compare(File a, File b) {
                return a.getName().compareToIgnoreCase(b.getName());
            }
        });
        for (File f : files) {
            if (f.isFile() && isContainerName(f.getName())) out.add(f);
        }
        return out;
    }

    List<SafDlc> loadSafDlcs() {
        List<SafDlc> out = new ArrayList<>();
        String raw = prefs().getString("dlc_saf_entries", "");
        if (raw == null || raw.isEmpty()) return out;
        for (String line : raw.split("\n")) {
            if (line.isEmpty()) continue;
            String[] p = line.split("\t", -1);
            if (p.length >= 2 && !p[0].isEmpty()) {
                out.add(new SafDlc(p[0], p[1], p.length >= 3 ? p[2] : ""));
            }
        }
        return out;
    }

    void saveSafDlcs(List<SafDlc> list) {
        StringBuilder sb = new StringBuilder();
        for (SafDlc d : list) {
            sb.append(d.uri).append('\t').append(d.name.replace('\t', ' ').replace('\n', ' '))
                    .append('\t').append(d.tids.replace('\t', ' ').replace('\n', ' ')).append('\n');
        }
        prefs().edit().putString("dlc_saf_entries", sb.toString()).apply();
    }

    int totalDlcCount() {
        int n = listDirDlcs(internalDlcDir()).size() + loadSafDlcs().size();
        if (hasAccess()) n += listDirDlcs(externalDlcDir()).size();
        return n;
    }

    boolean uriReadable(String uriStr) {
        if (uriStr == null || uriStr.isEmpty()) return false;
        try (ParcelFileDescriptor f = getContentResolver().openFileDescriptor(Uri.parse(uriStr), "r")) {
            return f != null;
        } catch (Exception e) {
            return false;
        }
    }

    boolean gameReadable() { return uriReadable(gameUri()); }

    String expectedImportKey() {
        String base = gameName();
        String upd = updateName();
        return (updateUri() != null && !upd.isEmpty()) ? (base + " + " + upd) : base;
    }

    boolean prepared() {
        File note = new File(dataDir(), "spirv/import.txt");
        if (!note.canRead()) return false;
        try (BufferedReader r = new BufferedReader(new FileReader(note))) {
            return expectedImportKey().equals(r.readLine());
        } catch (Exception e) {
            return false;
        }
    }

    boolean hasFolderData() {
        return new File(dataDir(), "exefs/main").canRead() && new File(dataDir(), "exefs/sdk").canRead();
    }

    String configGameNsp() {
        String p = config.get("NX_GAME_NSP");
        return (p != null && !p.isEmpty() && new File(p).canRead()) ? p : null;
    }

    String configUpdateNsp() {
        String p = config.get("NX_UPDATE_NSP");
        return (p != null && !p.isEmpty() && new File(p).canRead()) ? p : null;
    }

    boolean hasConfigNsp() {
        String p = configGameNsp();
        if (p == null) return false;
        String k = config.get("NX_KEYS");
        return (k != null && !k.isEmpty() && new File(k).canRead()) || hasKeys();
    }

    boolean hasData() {
        return hasFolderData() || hasConfigNsp() || (gameUri() != null && gameReadable());
    }

    void pick(int request, String type, boolean multiple) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType(type);
        if (multiple) i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        startActivityForResult(i, request);
    }

    void prepare() {
        Intent i = new Intent(this, ImportActivity.class);
        i.putExtra(ImportActivity.EXTRA_URI, gameUri());
        i.putExtra(ImportActivity.EXTRA_NAME, gameName());
        if (updateUri() != null) {
            i.putExtra(ImportActivity.EXTRA_UPDATE_URI, updateUri());
            i.putExtra(ImportActivity.EXTRA_UPDATE_NAME, updateName());
        }
        List<SafDlc> saf = loadSafDlcs();
        if (!saf.isEmpty()) {
            ArrayList<String> uris = new ArrayList<>();
            ArrayList<String> names = new ArrayList<>();
            for (SafDlc d : saf) {
                uris.add(d.uri);
                names.add(d.name);
            }
            i.putStringArrayListExtra(ImportActivity.EXTRA_DLC_URIS, uris);
            i.putStringArrayListExtra(ImportActivity.EXTRA_DLC_NAMES, names);
        }
        i.putExtra(ImportActivity.EXTRA_DLC_DIRS, new String[] {
                internalDlcDir().getPath(), externalDlcDir().getPath()
        });
        i.putExtra(ImportActivity.EXTRA_IMPORT_KEY, expectedImportKey());
        startActivityForResult(i, PREPARE);
    }

    static void unsetEnvQuiet(String key) {
        try {
            Os.unsetenv(key);
        } catch (Exception ignored) {
        }
    }

    boolean openGameForRuntime() {
        try {
            unsetEnvQuiet("NX_UPDATE_FD");
            unsetEnvQuiet("NX_UPDATE_NAME");
            unsetEnvQuiet("NX_DLC_DIRS");
            String prevCnt = Os.getenv("NX_DLC_COUNT");
            if (prevCnt != null) {
                try {
                    int pc = Integer.parseInt(prevCnt);
                    for (int k = 0; k < pc; k++) {
                        unsetEnvQuiet("NX_DLC_FD_" + k);
                        unsetEnvQuiet("NX_DLC_NAME_" + k);
                    }
                } catch (Exception ignored) {
                }
            }
            unsetEnvQuiet("NX_DLC_COUNT");

            ParcelFileDescriptor f = getContentResolver().openFileDescriptor(Uri.parse(gameUri()), "r");
            if (f == null) return false;
            Os.setenv("NX_GAME_FD", String.valueOf(f.detachFd()), true);
            Os.setenv("NX_GAME_NAME", gameName(), true);
            Os.setenv("NX_KEYS", keysFile(this, "prod.keys").getPath(), true);
            File tk = keysFile(this, "title.keys");
            if (tk.exists()) Os.setenv("NX_TITLE_KEYS", tk.getPath(), true);
            else unsetEnvQuiet("NX_TITLE_KEYS");

            if (updateUri() != null) {
                ParcelFileDescriptor uf = getContentResolver().openFileDescriptor(Uri.parse(updateUri()), "r");
                if (uf == null) return false;
                Os.setenv("NX_UPDATE_FD", String.valueOf(uf.detachFd()), true);
                Os.setenv("NX_UPDATE_NAME", updateName(), true);
            }

            Os.setenv("NX_DLC_DIRS", internalDlcDir().getPath() + ":" + externalDlcDir().getPath(), true);

            List<SafDlc> saf = loadSafDlcs();
            int idx = 0;
            for (SafDlc d : saf) {
                try {
                    ParcelFileDescriptor df = getContentResolver().openFileDescriptor(Uri.parse(d.uri), "r");
                    if (df != null) {
                        Os.setenv("NX_DLC_FD_" + idx, String.valueOf(df.detachFd()), true);
                        Os.setenv("NX_DLC_NAME_" + idx, d.name, true);
                        idx++;
                    }
                } catch (Exception ignored) {
                }
            }
            if (idx > 0) Os.setenv("NX_DLC_COUNT", String.valueOf(idx), true);
            return true;
        } catch (Exception e) {
            return false;
        }
    }

    static String regionLabel(String baseTid) {
        if ("0100CBB027BA4000".equalsIgnoreCase(baseTid)) return "Global";
        return baseTid == null ? "" : baseTid;
    }

    String[] inspectUri(Uri uri, String name, String[] errOut) {
        File pk = keysFile(this, "prod.keys");
        File tk = keysFile(this, "title.keys");
        try (ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "r")) {
            if (pfd == null) {
                if (errOut != null && errOut.length > 0) errOut[0] = "Cannot open file";
                return null;
            }
            String[] info = Importer.inspect(pfd.getFd(), name, pk.getPath(), tk.exists() ? tk.getPath() : "");
            if (info == null && errOut != null && errOut.length > 0) errOut[0] = Importer.error();
            return info;
        } catch (Exception e) {
            if (errOut != null && errOut.length > 0) errOut[0] = String.valueOf(e.getMessage());
            return null;
        }
    }

    String resolveBaseTid() {
        String tid = baseTid();
        if (!tid.isEmpty()) return tid;
        if (gameUri() == null || !hasKeys()) return "";
        String[] info = inspectUri(Uri.parse(gameUri()), gameName(), null);
        if (info != null && !info[4].isEmpty()) {
            prefs().edit().putString("base_tid", info[4]).apply();
            return info[4];
        }
        return "";
    }

    long documentSize(Uri uri) {
        try (android.database.Cursor c = getContentResolver().query(uri, null, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                int idx = c.getColumnIndex(OpenableColumns.SIZE);
                if (idx >= 0 && !c.isNull(idx)) return c.getLong(idx);
            }
        } catch (Exception ignored) {
        }
        try (ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "r")) {
            if (pfd != null) return pfd.getStatSize();
        } catch (Exception ignored) {
        }
        return -1;
    }

    static String sanitizeFilename(String name) {
        String s = name == null ? "dlc.nsp" : name.replace('/', '_').replace('\\', '_').replace('\0', '_').trim();
        if (s.isEmpty() || s.equals(".") || s.equals("..")) s = "dlc.nsp";
        if (!isContainerName(s)) s = s + ".nsp";
        return s;
    }

    void requireKeysPrompt() {
        new AlertDialog.Builder(this)
                .setTitle(t("Faltan las claves", "Keys required"))
                .setMessage(t("Primero elige prod.keys para verificar e instalar actualizaciones y DLCs.",
                        "Choose prod.keys first so the launcher can verify and install updates and DLCs."))
                .setPositiveButton(t("Elegir prod.keys", "Choose prod.keys"), new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int w) {
                        pick(PICK_KEYS, "*/*", true);
                    }
                })
                .setNegativeButton(t("Cancelar", "Cancel"), null)
                .show();
    }

    void onGamePicked(final Uri uri) {
        try {
            getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
        } catch (Exception ignored) {
        }
        final String name = displayName(uri);
        if (!hasKeys()) {
            prefs().edit().putString("uri", uri.toString()).putString("name", name).putString("base_tid", "").apply();
            refresh();
            return;
        }
        new Thread(new Runnable() {
            @Override
            public void run() {
                String[] err = new String[1];
                final String[] info = inspectUri(uri, name, err);
                final String errMsg = err[0];
                runOnUiThread(new Runnable() {
                    @Override
                    public void run() {
                        if (info == null) {
                            tell(t("Archivo no válido", "Invalid game file"),
                                    t("No se pudo leer el archivo del juego:\n", "Could not read game file:\n") + errMsg);
                            return;
                        }
                        String kind = info[0], baseId = info[1], updId = info[2], aocs = info[3], bbtagBase = info[4];
                        if (baseId.isEmpty()) {
                            if (!updId.isEmpty()) {
                                tell(t("Es una actualización", "This is an update NSP"),
                                        t("Este archivo es una actualización (" + updId + "), no el juego base.\nUsa la opción 'Actualización (.nsp)' -> Instalar.",
                                                "This file is an update (" + updId + "), not the base game.\nUse 'Update (.nsp)' -> Install instead."));
                            } else if (!aocs.isEmpty()) {
                                tell(t("Es un DLC", "This is a DLC NSP"),
                                        t("Este archivo es un DLC, no el juego base.\nUsa la opción 'DLC (.nsp)' -> Instalar.",
                                                "This file is a DLC, not the base game.\nUse 'DLC (.nsp)' -> Install instead."));
                            } else {
                                tell(t("Sin juego base", "No base game found"),
                                        t("El archivo elegido no contiene un juego base válido.",
                                                "The selected file does not contain a valid base game."));
                            }
                            return;
                        }
                        if (bbtagBase.isEmpty()) {
                            tell(t("Juego no compatible", "Unsupported game"),
                                    t("Title ID no compatible: " + baseId + "\nSe esperaba Avatar Legends: The Fighting Game (USA/EUR/JPN).",
                                            "Unsupported Title ID: " + baseId + "\nExpected Avatar Legends: The Fighting Game (USA/EUR/JPN)."));
                            return;
                        }
                        boolean clearedUpdate = false;
                        if (updateUri() != null && !updateTid().isEmpty()) {
                            String updBase = updateTid().length() == 16 ? (updateTid().substring(0, 13) + "000") : "";
                            if (!updBase.isEmpty() && !updBase.equalsIgnoreCase(bbtagBase)) {
                                prefs().edit().remove("update_uri").remove("update_name").remove("update_tid").apply();
                                clearedUpdate = true;
                            }
                        }
                        prefs().edit().putString("uri", uri.toString()).putString("name", name)
                                .putString("base_tid", bbtagBase).apply();
                        refresh();
                        if (clearedUpdate) {
                            Toast.makeText(Launcher.this,
                                    t("Actualización anterior quitada por cambio de región",
                                            "Previous update removed due to region change"), Toast.LENGTH_LONG).show();
                        }
                        if (!prepared()) prepare();
                    }
                });
            }
        }).start();
    }

    void onUpdatePicked(final Uri uri) {
        if (!hasKeys()) {
            requireKeysPrompt();
            return;
        }
        try {
            getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
        } catch (Exception ignored) {
        }
        final String name = displayName(uri);
        Toast.makeText(this, t("Verificando actualización…", "Verifying update…"), Toast.LENGTH_SHORT).show();
        new Thread(new Runnable() {
            @Override
            public void run() {
                String[] err = new String[1];
                final String[] info = inspectUri(uri, name, err);
                final String errMsg = err[0];
                final String currentBase = resolveBaseTid();
                runOnUiThread(new Runnable() {
                    @Override
                    public void run() {
                        if (info == null) {
                            tell(t("Actualización no válida", "Invalid update NSP"),
                                    t("No se pudo verificar la actualización:\n", "Could not verify update:\n") + errMsg);
                            return;
                        }
                        String baseId = info[1], updId = info[2], aocs = info[3], bbtagBase = info[4];
                        if (updId.isEmpty()) {
                            if (!aocs.isEmpty()) {
                                tell(t("Es un DLC", "This is a DLC NSP"),
                                        t("Este archivo es un DLC, no una actualización.\nUsa la opción 'DLC (.nsp)' -> Instalar.",
                                                "This file is a DLC, not an update.\nUse 'DLC (.nsp)' -> Install instead."));
                            } else if (!baseId.isEmpty()) {
                                tell(t("Es el juego base", "This is a base game NSP"),
                                        t("Este archivo es el juego base (" + baseId + "), no una actualización.",
                                                "This file is a base game (" + baseId + "), not an update."));
                            } else {
                                tell(t("Sin actualización", "No update found"),
                                        t("El archivo elegido no contiene una actualización de juego.",
                                                "The selected file does not contain a game update."));
                            }
                            return;
                        }
                        if (bbtagBase.isEmpty()) {
                            tell(t("Actualización no compatible", "Unsupported update"),
                                    t("Title ID no compatible: " + updId + "\nSe esperaba una actualización de Avatar Legends: The Fighting Game.",
                                            "Unsupported Title ID: " + updId + "\nExpected a Avatar Legends: The Fighting Game update."));
                            return;
                        }
                        if (!currentBase.isEmpty() && !currentBase.equalsIgnoreCase(bbtagBase)) {
                            tell(t("Región distinta", "Region mismatch"),
                                    t("Esta actualización es de " + regionLabel(bbtagBase) + " (" + updId + "), pero tu juego base es de "
                                                    + regionLabel(currentBase) + " (" + currentBase + ").",
                                            "This update is " + regionLabel(bbtagBase) + " (" + updId + "), but your base game is "
                                                    + regionLabel(currentBase) + " (" + currentBase + ")."));
                            return;
                        }
                        prefs().edit()
                                .putString("update_uri", uri.toString())
                                .putString("update_name", name)
                                .putString("update_tid", updId)
                                .apply();
                        refresh();
                        Toast.makeText(Launcher.this,
                                t("Actualización instalada: ", "Update installed: ") + name, Toast.LENGTH_LONG).show();
                        if (gameUri() != null && hasAccess() && !prepared()) prepare();
                    }
                });
            }
        }).start();
    }

    void removeUpdate() {
        String u = updateUri();
        if (u == null) {
            Toast.makeText(this, t("No hay actualización instalada", "No update installed"), Toast.LENGTH_SHORT).show();
            return;
        }
        try {
            getContentResolver().releasePersistableUriPermission(Uri.parse(u), Intent.FLAG_GRANT_READ_URI_PERMISSION);
        } catch (Exception ignored) {
        }
        prefs().edit().remove("update_uri").remove("update_name").remove("update_tid").apply();
        refresh();
        Toast.makeText(this, t("Actualización quitada", "Update removed"), Toast.LENGTH_SHORT).show();
    }

    void onDlcsPicked(Intent data) {
        if (!hasKeys()) {
            requireKeysPrompt();
            return;
        }
        final List<Uri> uris = new ArrayList<>();
        if (data.getClipData() != null) {
            for (int k = 0; k < data.getClipData().getItemCount(); k++) {
                Uri u = data.getClipData().getItemAt(k).getUri();
                if (u != null) uris.add(u);
            }
        } else if (data.getData() != null) {
            uris.add(data.getData());
        }
        if (uris.isEmpty()) return;
        Toast.makeText(this,
                String.format(Locale.ROOT, t("Instalando %d archivo(s) DLC…", "Installing %d DLC file(s)…"), uris.size()),
                Toast.LENGTH_SHORT).show();

        new Thread(new Runnable() {
            @Override
            public void run() {
                final String currentBase = resolveBaseTid();
                final List<SafDlc> safList = loadSafDlcs();
                int installedFiles = 0;
                int installedPacks = 0;
                final List<String> skipped = new ArrayList<>();
                File dstDir = internalDlcDir();

                for (Uri u : uris) {
                    String name = displayName(u);
                    String[] err = new String[1];
                    String[] info = inspectUri(u, name, err);
                    if (info == null) {
                        skipped.add(name + ": " + (err[0] != null ? err[0] : "unreadable"));
                        continue;
                    }
                    String baseId = info[1], updId = info[2], aocs = info[3], bbtagBase = info[4];
                    if (aocs.isEmpty()) {
                        if (!updId.isEmpty())
                            skipped.add(name + ": " + t("es una actualización (usa el botón Actualización)", "is an update NSP (use Update button)"));
                        else if (!baseId.isEmpty())
                            skipped.add(name + ": " + t("es el juego base", "is a base game NSP"));
                        else
                            skipped.add(name + ": " + t("no contiene DLC", "contains no DLC"));
                        continue;
                    }
                    if (bbtagBase.isEmpty()) {
                        skipped.add(name + ": " + t("no es un DLC de Avatar Legends (" + aocs + ")", "not a Avatar Legends DLC (" + aocs + ")"));
                        continue;
                    }
                    if (!currentBase.isEmpty() && !currentBase.equalsIgnoreCase(bbtagBase)) {
                        skipped.add(name + ": " + t("región " + regionLabel(bbtagBase) + " distinta al juego base " + regionLabel(currentBase),
                                "region " + regionLabel(bbtagBase) + " does not match base game " + regionLabel(currentBase)));
                        continue;
                    }
                    int packCount = aocs.split(",").length;
                    long sz = documentSize(u);
                    if (sz >= 0 && sz <= MAX_COPY_DLC_BYTES) {
                        String safeName = sanitizeFilename(name);
                        File dest = new File(dstDir, safeName);
                        File tmp = new File(dstDir, safeName + ".tmp");
                        try (InputStream in = getContentResolver().openInputStream(u);
                             OutputStream out = new FileOutputStream(tmp)) {
                            if (in == null) throw new java.io.IOException("cannot open input stream");
                            byte[] buf = new byte[65536];
                            int r;
                            while ((r = in.read(buf)) > 0) out.write(buf, 0, r);
                        } catch (Exception e) {
                            tmp.delete();
                            skipped.add(name + ": " + e.getMessage());
                            continue;
                        }
                        if (dest.exists()) dest.delete();
                        if (!tmp.renameTo(dest)) {
                            tmp.delete();
                            skipped.add(name + ": " + t("no se pudo guardar", "could not save file"));
                            continue;
                        }
                        installedFiles++;
                        installedPacks += packCount;
                    } else {
                        try {
                            getContentResolver().takePersistableUriPermission(u, Intent.FLAG_GRANT_READ_URI_PERMISSION);
                        } catch (Exception ignored) {
                        }
                        String uriStr = u.toString();
                        for (int i = safList.size() - 1; i >= 0; i--) {
                            if (safList.get(i).uri.equals(uriStr) || safList.get(i).name.equalsIgnoreCase(name)) {
                                safList.remove(i);
                            }
                        }
                        safList.add(new SafDlc(uriStr, name, aocs));
                        installedFiles++;
                        installedPacks += packCount;
                    }
                }
                saveSafDlcs(safList);
                final int okFiles = installedFiles;
                final int okPacks = installedPacks;
                runOnUiThread(new Runnable() {
                    @Override
                    public void run() {
                        refresh();
                        StringBuilder msg = new StringBuilder();
                        if (okFiles > 0) {
                            msg.append(String.format(Locale.ROOT,
                                    t("Instalados %d archivo(s) DLC (%d contenido(s)).\nTotal instalados: %d.",
                                            "Installed %d DLC file(s) (%d pack(s)).\nTotal installed: %d."),
                                    okFiles, okPacks, totalDlcCount()));
                        } else {
                            msg.append(t("No se instaló ningún DLC.", "No DLC was installed."));
                        }
                        if (!skipped.isEmpty()) {
                            msg.append("\n\n").append(t("Omitidos:", "Skipped:")).append("\n");
                            for (int i = 0; i < Math.min(skipped.size(), 10); i++) {
                                msg.append("• ").append(skipped.get(i)).append("\n");
                            }
                            if (skipped.size() > 10) {
                                msg.append("… +").append(skipped.size() - 10);
                            }
                        }
                        tell(t("DLC (.nsp)", "DLC (.nsp)"), msg.toString().trim());
                    }
                });
            }
        }).start();
    }

    void manageDlcs() {
        final List<File> internalFiles = listDirDlcs(internalDlcDir());
        final List<File> externalFiles = hasAccess() ? listDirDlcs(externalDlcDir()) : new ArrayList<File>();
        final List<SafDlc> safDlcs = loadSafDlcs();
        final List<String> labels = new ArrayList<>();
        final List<Object> refs = new ArrayList<>();

        for (File f : internalFiles) {
            labels.add(f.getName());
            refs.add(f);
        }
        for (File f : externalFiles) {
            labels.add(f.getName() + " [sdcard/dlc]");
            refs.add(f);
        }
        for (SafDlc d : safDlcs) {
            labels.add(d.name + " [linked]");
            refs.add(d);
        }
        if (labels.isEmpty()) {
            Toast.makeText(this, t("No hay DLCs instalados", "No DLCs installed"), Toast.LENGTH_SHORT).show();
            return;
        }
        final String[] items = labels.toArray(new String[0]);
        new AlertDialog.Builder(this)
                .setTitle(String.format(Locale.ROOT, t("DLC instalados (%d) — pulsa para quitar",
                        "Installed DLCs (%d) — tap to remove"), items.length))
                .setItems(items, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        final Object ref = refs.get(which);
                        final String label = items[which];
                        new AlertDialog.Builder(Launcher.this)
                                .setTitle(t("Quitar DLC", "Remove DLC"))
                                .setMessage(label)
                                .setPositiveButton(t("Quitar", "Remove"), new DialogInterface.OnClickListener() {
                                    @Override
                                    public void onClick(DialogInterface d2, int w2) {
                                        if (ref instanceof File) {
                                            ((File) ref).delete();
                                        } else if (ref instanceof SafDlc) {
                                            SafDlc sd = (SafDlc) ref;
                                            List<SafDlc> cur = loadSafDlcs();
                                            for (int i = cur.size() - 1; i >= 0; i--) {
                                                if (cur.get(i).uri.equals(sd.uri)) cur.remove(i);
                                            }
                                            saveSafDlcs(cur);
                                        }
                                        refresh();
                                        Toast.makeText(Launcher.this, t("DLC quitado", "DLC removed"), Toast.LENGTH_SHORT).show();
                                    }
                                })
                                .setNegativeButton(t("Cancelar", "Cancel"), null)
                                .show();
                    }
                })
                .setNeutralButton(t("Quitar todos", "Remove all"), new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        for (File f : internalFiles) f.delete();
                        for (File f : externalFiles) f.delete();
                        saveSafDlcs(new ArrayList<SafDlc>());
                        refresh();
                        Toast.makeText(Launcher.this, t("Todos los DLCs quitados", "All DLCs removed"), Toast.LENGTH_SHORT).show();
                    }
                })
                .setPositiveButton(t("Cerrar", "Close"), null)
                .show();
    }

    void onIconPicked(Uri uri) {
        try {
            Bitmap src;
            try (InputStream in = getContentResolver().openInputStream(uri)) {
                src = BitmapFactory.decodeStream(in);
            }
            if (src == null) throw new IllegalArgumentException("not a picture");
            int side = Math.min(src.getWidth(), src.getHeight());
            Bitmap square = Bitmap.createBitmap(src, (src.getWidth() - side) / 2, (src.getHeight() - side) / 2, side, side);
            Bitmap icon = Bitmap.createScaledBitmap(square, 432, 432, true);
            ShortcutManager sm = getSystemService(ShortcutManager.class);
            if (sm == null || !sm.isRequestPinShortcutSupported()) {
                tell(t("Icono", "Icon"), t("Tu pantalla de inicio no admite accesos directos.",
                        "Your home screen does not support shortcuts."));
                return;
            }
            Intent launch = new Intent(this, Launcher.class).setAction(Intent.ACTION_MAIN);
            ShortcutInfo info = new ShortcutInfo.Builder(this, "picture_" + System.currentTimeMillis())
                    .setShortLabel("Avatar Legends").setLongLabel("Avatar Legends").setIcon(Icon.createWithAdaptiveBitmap(icon))
                    .setIntent(launch).build();
            sm.requestPinShortcut(info, null);
            tell(t("Icono", "Icon"), t("Acepta el aviso para poner el acceso directo con tu imagen en la pantalla de inicio. "
                            + "El icono del cajón de apps no cambia: Android no deja que una app cambie el suyo.",
                    "Accept the prompt to put the shortcut with your picture on the home screen. The icon in the app "
                            + "drawer stays: Android does not let an app change its own."));
        } catch (Exception e) {
            tell(t("Icono", "Icon"), t("No se pudo usar esa imagen.", "That picture could not be used."));
        }
    }

    void onKeysPicked(Intent data) {
        File dir = new File(getFilesDir(), "keys");
        if (!dir.exists()) dir.mkdirs();
        List<Uri> uris = new ArrayList<>();
        if (data.getClipData() != null) {
            for (int k = 0; k < data.getClipData().getItemCount(); k++)
                uris.add(data.getClipData().getItemAt(k).getUri());
        } else if (data.getData() != null) {
            uris.add(data.getData());
        }
        boolean prod = false;
        for (Uri u : uris) {
            String n = displayName(u).toLowerCase(Locale.ROOT);
            String target = n.contains("title") ? "title.keys" : "prod.keys";
            if (target.equals("prod.keys")) prod = true;
            try (InputStream in = getContentResolver().openInputStream(u);
                 OutputStream out = new FileOutputStream(new File(dir, target))) {
                if (in != null) {
                    byte[] buf = new byte[8192];
                    int r;
                    while ((r = in.read(buf)) > 0) out.write(buf, 0, r);
                }
            } catch (Exception ignored) {
            }
        }
        if (!prod && !hasKeys()) {
            tell(t("Claves no válidas", "Not a keys file"),
                    t("Ese archivo no tiene las claves. Elige el prod.keys de tu consola.",
                            "That file has no keys. Choose your console's prod.keys."));
        } else {
            Toast.makeText(this, t("Claves guardadas", "Keys saved"), Toast.LENGTH_SHORT).show();
            refresh();
            if (gameUri() != null && !prepared()) prepare();
        }
    }

    // ---- custom GPU driver ------------------------------------------------------------------------------------
    TextView driverName;

    File driverDir() {
        File d = new File(getFilesDir(), "gpu_driver");
        if (!d.exists()) d.mkdirs();
        return d;
    }

    String activeDriver() {
        try (java.io.BufferedReader r = new java.io.BufferedReader(new FileReader(new File(driverDir(), "active.txt")))) {
            String line = r.readLine();
            return line == null ? "" : line.trim();
        } catch (Exception e) {
            return "";
        }
    }

    void showDriver() {
        if (driverName == null) return;
        String a = activeDriver();
        driverName.setText(a.isEmpty() ? t("Driver de GPU: del sistema", "GPU driver: system")
                : String.format(Locale.ROOT, t("Driver de GPU: %s", "GPU driver: %s"), a));
    }

    void removeDriver() {
        File[] files = driverDir().listFiles();
        if (files != null) for (File f : files) f.delete();
        showDriver();
        Toast.makeText(this, t("Driver del sistema activado", "System driver restored"), Toast.LENGTH_LONG).show();
    }

    static void copyDriverStream(InputStream in, File dest) throws java.io.IOException {
        try (OutputStream out = new FileOutputStream(dest)) {
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
    }

    void importDriver(Uri uri) {
        try {
            String picked = displayName(uri);
            File dir = driverDir();
            File[] old = dir.listFiles();
            if (old != null) for (File f : old) f.delete();
            String libName = null;
            if (picked.toLowerCase(Locale.ROOT).endsWith(".zip")) {
                String soEntry = null, wanted = null;
                try (java.util.zip.ZipInputStream zin = new java.util.zip.ZipInputStream(getContentResolver().openInputStream(uri))) {
                    java.util.zip.ZipEntry e;
                    while ((e = zin.getNextEntry()) != null) {
                        String base = new File(e.getName()).getName();
                        if (e.isDirectory()) continue;
                        if (base.equals("meta.json")) {
                            java.io.ByteArrayOutputStream bo = new java.io.ByteArrayOutputStream();
                            byte[] buf = new byte[8192];
                            int n;
                            while ((n = zin.read(buf)) > 0) bo.write(buf, 0, n);
                            java.util.regex.Matcher m = java.util.regex.Pattern.compile("\"libraryName\"\\s*:\\s*\"([^\"]+)\"")
                                    .matcher(bo.toString("UTF-8"));
                            if (m.find()) wanted = m.group(1);
                        } else if (base.endsWith(".so")) {
                            copyDriverStream(zin, new File(dir, base));
                            if (soEntry == null) soEntry = base;
                        }
                    }
                }
                libName = wanted != null && new File(dir, wanted).exists() ? wanted : soEntry;
            } else {
                libName = picked.endsWith(".so") ? picked : picked + ".so";
                try (InputStream in = getContentResolver().openInputStream(uri)) {
                    if (in == null) throw new java.io.IOException("Cannot open selected file");
                    copyDriverStream(in, new File(dir, libName));
                }
            }
            if (libName == null) throw new java.io.IOException(t("No hay ningun .so dentro", "No .so file inside"));
            try (FileWriter w = new FileWriter(new File(dir, "active.txt"))) {
                w.write(libName + "\n");
            }
            showDriver();
            new AlertDialog.Builder(this)
                    .setTitle(t("Driver importado", "Driver imported"))
                    .setMessage(String.format(Locale.ROOT, t("%s\n\nCierra el juego por completo y abrelo otra vez. Para volver al driver del sistema pulsa Quitar.",
                            "%s\n\nClose the game completely and start it again. To go back to the system driver press Remove."), libName))
                    .setPositiveButton("OK", null)
                    .show();
        } catch (Exception e) {
            new AlertDialog.Builder(this)
                    .setTitle(t("No se pudo importar el driver", "Driver import failed"))
                    .setMessage(String.valueOf(e.getMessage()))
                    .setPositiveButton("OK", null)
                    .show();
        }
    }

    void exportLogs() {
        try {
            File dl = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS);
            if (!dl.exists()) dl.mkdirs();
            File out = new File(dl, "avatar-log.txt");
            StringBuilder sb = new StringBuilder();
            sb.append("=== Avatar Legends Recomp Log Export ===\n");
            sb.append("Device: ").append(Build.MANUFACTURER).append(" ").append(Build.MODEL).append("\n");
            sb.append("Android: ").append(Build.VERSION.RELEASE).append(" (API ").append(Build.VERSION.SDK_INT).append(")\n");
            sb.append("Date: ").append(new java.util.Date().toString()).append("\n\n");

            try {
                Process p = Runtime.getRuntime().exec(new String[] {"logcat", "-d", "-t", "500"});
                try (BufferedReader br = new BufferedReader(new java.io.InputStreamReader(p.getInputStream()))) {
                    String line;
                    while ((line = br.readLine()) != null) sb.append(line).append("\n");
                }
            } catch (Exception e) {
                sb.append("logcat capture error: ").append(e.getMessage()).append("\n");
            }

            File nxLog = new File(dataDir(), "nx.log");
            if (nxLog.exists()) {
                sb.append("\n=== nx.log ===\n");
                try (BufferedReader br = new BufferedReader(new FileReader(nxLog))) {
                    String line;
                    while ((line = br.readLine()) != null) sb.append(line).append("\n");
                }
            }

            File nxLogPrev = new File(dataDir(), "nx.log.prev");
            if (nxLogPrev.exists()) {
                sb.append("\n=== nx.log.prev ===\n");
                try (BufferedReader br = new BufferedReader(new FileReader(nxLogPrev))) {
                    String line;
                    while ((line = br.readLine()) != null) sb.append(line).append("\n");
                }
            }

            try (FileWriter fw = new FileWriter(out)) {
                fw.write(sb.toString());
            }

            Toast.makeText(this, t("Registros exportados a Download/avatar-log.txt",
                    "Logs exported to Download/avatar-log.txt"), Toast.LENGTH_SHORT).show();

            Uri logUri = Uri.parse("content://" + getPackageName() + ".logprovider" + out.getAbsolutePath());
            Intent share = new Intent(Intent.ACTION_SEND);
            share.setType("text/plain");
            share.putExtra(Intent.EXTRA_STREAM, logUri);
            share.putExtra(Intent.EXTRA_SUBJECT, "Avatar Legends Debug Log");
            share.setClipData(android.content.ClipData.newRawUri("Log", logUri));
            share.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            startActivity(Intent.createChooser(share, t("Compartir archivo de registros", "Share log file")));
        } catch (Exception e) {
            Toast.makeText(this, t("Error al exportar registros: " + e.getMessage(),
                    "Error exporting logs: " + e.getMessage()), Toast.LENGTH_LONG).show();
        }
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
        options.add(new Option("NX_RENDER_RES", "Resolución", "Resolution",
                new String[] {"540p", "720p", "480p", "1080p"},
                new String[] {"540p (Fluido)", "720p", "480p (Máx. FPS)", "1080p"},
                new String[] {"540p (Smooth)", "720p", "480p (Max FPS)", "1080p"}, 0));
        options.add(new Option("NX_STRETCH", "Pantalla completa", "Fullscreen",
                new String[] {"0", "1"},
                new String[] {"No (bordes negros)", "Sí (estirar)"},
                new String[] {"No (black bars)", "Yes (stretch)"}, 0));
        options.add(new Option("GRAPHICS", "Texturas", "Textures", new String[] {"high", "medium", "low"},
                new String[] {"Altas", "Medias", "Bajas"}, new String[] {"High", "Medium", "Low"}, 0));
        options.add(new Option("NX_FRAMESKIP", "Saltar cuadros si va lento", "Skip frames when slow",
                new String[] {"0", "1"}, new String[] {"Nunca", "Automático"}, new String[] {"Never", "Auto"}, 0));
        options.add(new Option("NX_SHOW_FPS", "Contador de FPS", "FPS counter", new String[] {"0", "1"},
                new String[] {"Desactivado", "Activado"}, new String[] {"Off", "On"}, 0));
        options.add(new Option("NX_TOUCH_SHOW", "Controles táctiles", "On-screen controls", new String[] {"1", "0"},
                new String[] {"Activados", "Desactivados"}, new String[] {"On", "Off"}, 0));
        options.add(new Option("NX_TOUCH_HIDE", "Ocultar controles", "Hide controls", new String[] {"0", "1"},
                new String[] {"No (visibles)", "Sí (invisibles)"}, new String[] {"No (visible)", "Yes (invisible)"}, 0));
        options.add(new Option("NX_TOUCH_LABELS", "Etiquetas de botones", "Button labels",
                new String[] {"0", "1"},
                new String[] {"Avatar Legends (A B C D P)", "Switch (Y X A B R)"},
                new String[] {"Avatar Legends (A B C D P)", "Switch (Y X A B R)"}, 0));
        options.add(new Option("NX_TOUCH_STICK_MODE", "Modo del stick izquierdo", "Left stick mode",
                new String[] {"1", "0", "2"},
                new String[] {"Flotante 8-dir (Lucha)", "Fijo 8-dir (Arcade)", "Analógico clásico"},
                new String[] {"Floating 8-Way (Fighting)", "Fixed 8-Way (Arcade)", "Classic Analog"}, 0));
        options.add(new Option("NX_TOUCH_RSTICK_MODE", "Modo del stick derecho", "Right stick mode",
                new String[] {"1", "0", "2"},
                new String[] {"Flotante (Antideriva)", "Fijo", "Flotante clásico"},
                new String[] {"Floating (Anti-Drift)", "Fixed", "Classic Floating"}, 0));
        options.add(new Option("NX_TOUCH_DIAG", "Sensibilidad diagonal (236/214)", "Diagonal sensitivity (236/214)",
                new String[] {"1", "0", "2"},
                new String[] {"Fácil (54°)", "Equilibrada (45°)", "Estricta (36°)"},
                new String[] {"Easy Diagonals (54°)", "Balanced (45°)", "Strict Cardinals (36°)"}, 0));
        options.add(new Option("NX_TOUCH_SIZE", "Tamaño de los botones", "Button size",
                new String[] {"80", "100", "115", "130"},
                new String[] {"Pequeño (80%)", "Normal (100%)", "Grande (115%)", "Muy grande (130%)"},
                new String[] {"Small (80%)", "Normal (100%)", "Large (115%)", "XL (130%)"}, 1));
        options.add(new Option("NX_TOUCH_OPACITY", "Opacidad de los botones", "Button opacity",
                new String[] {"30", "50", "75", "85", "100"},
                new String[] {"Muy baja (30%)", "Baja (50%)", "Media (75%)", "Normal (85%)", "Alta (100%)"},
                new String[] {"Very low (30%)", "Low (50%)", "Medium (75%)", "Normal (85%)", "High (100%)"}, 3));
        options.add(new Option("NX_SLOWMO_MODE", "Botón de cámara lenta", "Slow-motion button",
                new String[] {"0", "1", "2", "3"},
                new String[] {"Desactivado", "Alternar (tocar)", "Mantener pulsado", "Ciclar (100→75→50→25→10%)"},
                new String[] {"Off", "Toggle (tap on/off)", "Hold (while pressed)", "Cycle (100→75→50→25→10%)"}, 0));
        options.add(new Option("NX_SLOWMO_SPEED", "Velocidad de cámara lenta", "Slow-motion speed",
                new String[] {"75", "50", "35", "25", "15", "10"},
                new String[] {"75% (45 fps)", "50% (30 fps)", "35% (21 fps)", "25% (15 fps)", "15% (9 fps)", "10% (6 fps)"},
                new String[] {"75% (45 fps)", "50% (30 fps)", "35% (21 fps)", "25% (15 fps)", "15% (9 fps)", "10% (6 fps)"}, 1));
        options.add(new Option("NX_FRAME_CTRL", "Botones de cuadros (F- / F+)", "On-screen frame buttons (F- / F+)",
                new String[] {"0", "1"},
                new String[] {"Desactivados", "Activados"},
                new String[] {"Off", "On"}, 0));
        options.add(new Option("NX_REWIND_BUFFER", "Búfer de Instant Replay / rebobinado", "Instant Replay / rewind buffer",
                new String[] {"0", "90", "180", "300", "600", "900", "1200"},
                new String[] {"Desactivado", "1.5s (90f)", "3s (180f)", "5s (300f)", "10s (600f)", "15s (900f)", "20s (1200f)"},
                new String[] {"Off", "1.5s (90f)", "3s (180f)", "5s (300f)", "10s (600f)", "15s (900f)", "20s (1200f)"}, 4));
        options.add(new Option("NX_REWIND_QUALITY", "Calidad de Instant Replay (YUV420)", "Instant Replay quality (YUV420)",
                new String[] {"3", "2", "1", "0"},
                new String[] {"Nativa (hasta 1080p)", "HD (720p)", "Equilibrada (540p)", "Compacta (360p)"},
                new String[] {"Full Native (up to 1080p)", "HD (720p)", "Balanced (540p)", "Compact (360p)"}, 2));
        options.add(new Option("NX_GAMEPAD_LAYOUT", "Botones del mando físico", "Physical gamepad buttons",
                new String[] {"0", "1"},
                new String[] {"Nintendo (A dcha, B abajo)", "Xbox / PC (A abajo, B dcha)"},
                new String[] {"Nintendo (A right, B down)", "Xbox / PC (A down, B right)"}, 0));
        build();
    }

    @Override
    protected void onResume() {
        super.onResume();
        refresh();
    }

    void showAddons() {
        if (updateLabel != null) {
            String u = updateName();
            if (updateUri() != null && !u.isEmpty()) {
                updateLabel.setText(t("Actualización (.nsp): ", "Update (.nsp): ") + u);
            } else if (gameUri() == null && configUpdateNsp() != null) {
                updateLabel.setText(t("Actualización (.nsp): ", "Update (.nsp): ") + new File(configUpdateNsp()).getName());
            } else {
                updateLabel.setText(t("Actualización (.nsp): Ninguna", "Update (.nsp): None"));
            }
        }
        if (dlcLabel != null) {
            int n = totalDlcCount();
            dlcLabel.setText(n == 0
                    ? t("DLC (.nsp): Ninguno", "DLC (.nsp): None")
                    : String.format(Locale.ROOT, t("DLC (.nsp): %d instalado(s)", "DLC (.nsp): %d installed"), n));
        }
    }

    boolean readyToPlay() {
        if (!hasAccess()) {
            askAccess();
            return false;
        }
        if (gameUri() != null) {
            if (!gameReadable()) {
                pick(PICK_GAME, "*/*", false);
                return false;
            }
            if (updateUri() != null && !uriReadable(updateUri())) {
                new AlertDialog.Builder(this)
                        .setTitle(t("Actualización no disponible", "Update file unavailable"))
                        .setMessage(t("No se puede leer la actualización instalada (" + updateName()
                                        + "). Quítala o vuelve a instalarla.",
                                "The installed update (" + updateName() + ") can no longer be read. Remove or reinstall it."))
                        .setPositiveButton(t("Reinstalar", "Reinstall"), new DialogInterface.OnClickListener() {
                            @Override
                            public void onClick(DialogInterface d, int w) {
                                pick(PICK_UPDATE, "*/*", false);
                            }
                        })
                        .setNeutralButton(t("Quitar", "Remove"), new DialogInterface.OnClickListener() {
                            @Override
                            public void onClick(DialogInterface d, int w) {
                                removeUpdate();
                            }
                        })
                        .setNegativeButton(t("Cancelar", "Cancel"), null)
                        .show();
                return false;
            }
            if (!hasKeys()) pick(PICK_KEYS, "*/*", true);
            else if (!prepared()) prepare();
            else return true;
            return false;
        }
        if (!hasData()) {
            pick(PICK_GAME, "*/*", false);
            return false;
        }
        return true;
    }

    void launch() {
        if (gameUri() != null && !openGameForRuntime()) {
            tell(t("No se pudo abrir el juego", "The game could not be opened"), gameName());
            return;
        }
        save();
        startActivity(new Intent(Launcher.this, GameActivity.class));
    }

    void addRow(LinearLayout root, String label, String button, View.OnClickListener click) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(4), 0, dp(4));
        TextView name = new TextView(this);
        name.setText(label);
        name.setTextColor(Color.WHITE);
        name.setTextSize(17);
        row.addView(name, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        Button b = new Button(this);
        b.setAllCaps(false);
        b.setMinWidth(dp(180));
        b.setText(button);
        b.setOnClickListener(click);
        row.addView(b);
        root.addView(row);
    }

    void build() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.rgb(8, 16, 30));
        int pad = dp(24);
        root.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("AVATAR LEGENDS: THE FIGHTING GAME");
        title.setTextColor(Color.rgb(56, 182, 255));
        title.setTextSize(30);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);

        status = new TextView(this);
        status.setTextColor(Color.rgb(208, 222, 238));
        status.setTextSize(14);
        status.setPadding(0, dp(6), 0, dp(14));
        root.addView(status);

        addRow(root, t("Archivo del juego (.nsp / .xci)", "Game file (.nsp / .xci)"), t("Elegir", "Choose"),
                new View.OnClickListener() {
                    @Override
                    public void onClick(View v) {
                        pick(PICK_GAME, "*/*", false);
                    }
                });

        LinearLayout updRow = new LinearLayout(this);
        updRow.setOrientation(LinearLayout.HORIZONTAL);
        updRow.setGravity(Gravity.CENTER_VERTICAL);
        updRow.setPadding(0, dp(4), 0, dp(4));
        updateLabel = new TextView(this);
        updateLabel.setTextColor(Color.WHITE);
        updateLabel.setTextSize(17);
        updRow.addView(updateLabel, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        Button updInstall = new Button(this);
        updInstall.setAllCaps(false);
        updInstall.setMinWidth(dp(88));
        updInstall.setText(t("Instalar", "Install"));
        updRow.addView(updInstall);
        Button updRemove = new Button(this);
        updRemove.setAllCaps(false);
        updRemove.setMinWidth(dp(88));
        updRemove.setText(t("Quitar", "Remove"));
        updRow.addView(updRemove);
        updInstall.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (!hasKeys()) requireKeysPrompt();
                else pick(PICK_UPDATE, "*/*", false);
            }
        });
        updRemove.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                removeUpdate();
            }
        });
        root.addView(updRow);

        LinearLayout dlcRow = new LinearLayout(this);
        dlcRow.setOrientation(LinearLayout.HORIZONTAL);
        dlcRow.setGravity(Gravity.CENTER_VERTICAL);
        dlcRow.setPadding(0, dp(4), 0, dp(4));
        dlcLabel = new TextView(this);
        dlcLabel.setTextColor(Color.WHITE);
        dlcLabel.setTextSize(17);
        dlcRow.addView(dlcLabel, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        Button dlcInstall = new Button(this);
        dlcInstall.setAllCaps(false);
        dlcInstall.setMinWidth(dp(88));
        dlcInstall.setText(t("Instalar", "Install"));
        dlcRow.addView(dlcInstall);
        Button dlcManage = new Button(this);
        dlcManage.setAllCaps(false);
        dlcManage.setMinWidth(dp(88));
        dlcManage.setText(t("Gestionar", "Manage"));
        dlcRow.addView(dlcManage);
        dlcInstall.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (!hasKeys()) requireKeysPrompt();
                else pick(PICK_DLC, "*/*", true);
            }
        });
        dlcManage.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                manageDlcs();
            }
        });
        root.addView(dlcRow);
        showAddons();

        addRow(root, t("Claves (prod.keys)", "Keys (prod.keys)"), t("Elegir", "Choose"), new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                pick(PICK_KEYS, "*/*", true);
            }
        });
        addRow(root, t("Icono", "Icon"), t("Elegir imagen", "Choose a picture"), new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                pick(PICK_ICON, "image/*", false);
            }
        });

        for (final Option o : options) {
            LinearLayout row = new LinearLayout(this);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(0, dp(4), 0, dp(4));
            TextView name = new TextView(this);
            name.setText(t(o.es, o.en));
            name.setTextColor(Color.WHITE);
            name.setTextSize(17);
            row.addView(name, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
            final Button value = new Button(this);
            value.setAllCaps(false);
            value.setMinWidth(dp(180));
            row.addView(value);
            value.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    o.pick = (o.pick + 1) % o.values.length;
                    value.setText((es ? o.labelsEs : o.labelsEn)[o.pick]);
                    save();
                }
            });
            value.setTag(o);
            root.addView(row);
        }

        LinearLayout edit = new LinearLayout(this);
        edit.setOrientation(LinearLayout.HORIZONTAL);
        edit.setGravity(Gravity.CENTER_VERTICAL);
        edit.setPadding(0, dp(4), 0, dp(4));
        TextView editName = new TextView(this);
        editName.setText(t("Controles táctiles, macros y cámara lenta", "Touch layout, macros & slow-motion"));
        editName.setTextColor(Color.WHITE);
        editName.setTextSize(17);
        edit.addView(editName, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        Button editButton = new Button(this);
        editButton.setAllCaps(false);
        editButton.setMinWidth(dp(180));
        editButton.setText(t("Personalizar", "Customize"));
        edit.addView(editButton);
        editButton.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (!hasAccess()) {
                    askAccess();
                    return;
                }
                save();
                startActivity(new Intent(Launcher.this, ControlsEditor.class));
            }
        });
        root.addView(edit);

        LinearLayout stepRow = new LinearLayout(this);
        stepRow.setOrientation(LinearLayout.HORIZONTAL);
        stepRow.setGravity(Gravity.CENTER_VERTICAL);
        stepRow.setPadding(0, dp(4), 0, dp(4));
        TextView stepLabel = new TextView(this);
        stepLabel.setText(t("Cuadros por toque (F− / F+)", "Frames per F− / F+ press"));
        stepLabel.setTextColor(Color.WHITE);
        stepLabel.setTextSize(17);
        stepRow.addView(stepLabel, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        frameStepBtn = new Button(this);
        frameStepBtn.setAllCaps(false);
        frameStepBtn.setMinWidth(dp(180));
        frameStepBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (!hasAccess()) {
                    askAccess();
                    return;
                }
                save();
                int cur = FrameStepDialog.readStep(config);
                FrameStepDialog.show(Launcher.this, cur, new FrameStepDialog.Listener() {
                    @Override
                    public void onStepSelected(int frames) {
                        FrameStepDialog.writeStep(frames);
                        refresh();
                    }
                });
            }
        });
        stepRow.addView(frameStepBtn);
        root.addView(stepRow);

        addRow(root, t("Mando físico: atajos y macros", "Physical gamepad: hotkeys & macros"),
                t("Configurar", "Configure"), new View.OnClickListener() {
                    @Override
                    public void onClick(View v) {
                        if (!hasAccess()) {
                            askAccess();
                            return;
                        }
                        save();
                        GamepadBindingsDialog.show(Launcher.this, new Runnable() {
                            @Override
                            public void run() {
                                load();
                            }
                        });
                    }
                });

        LinearLayout drvRow = new LinearLayout(this);
        drvRow.setOrientation(LinearLayout.HORIZONTAL);
        drvRow.setGravity(Gravity.CENTER_VERTICAL);
        drvRow.setPadding(0, dp(4), 0, dp(4));
        driverName = new TextView(this);
        driverName.setTextColor(Color.WHITE);
        driverName.setTextSize(17);
        drvRow.addView(driverName, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        Button drvImport = new Button(this);
        drvImport.setAllCaps(false);
        drvImport.setMinWidth(dp(88));
        drvImport.setText(t("Importar", "Import"));
        drvRow.addView(drvImport);
        Button drvRemove = new Button(this);
        drvRemove.setAllCaps(false);
        drvRemove.setMinWidth(dp(88));
        drvRemove.setText(t("Quitar", "Remove"));
        drvRow.addView(drvRemove);
        drvImport.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                pick(PICK_DRIVER, "*/*", false);
            }
        });
        drvRemove.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                removeDriver();
            }
        });
        root.addView(drvRow);
        showDriver();

        LinearLayout logsRow = new LinearLayout(this);
        logsRow.setOrientation(LinearLayout.HORIZONTAL);
        logsRow.setGravity(Gravity.CENTER_VERTICAL);
        logsRow.setPadding(0, dp(4), 0, dp(4));
        TextView logsName = new TextView(this);
        logsName.setText(t("Registros de errores", "Debug logs"));
        logsName.setTextColor(Color.WHITE);
        logsName.setTextSize(17);
        logsRow.addView(logsName, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        Button logsButton = new Button(this);
        logsButton.setAllCaps(false);
        logsButton.setMinWidth(dp(180));
        logsButton.setText(t("Exportar registros", "Export logs"));
        logsButton.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                exportLogs();
            }
        });
        logsRow.addView(logsButton);
        root.addView(logsRow);

        play = new Button(this);
        play.setTextSize(20);
        play.setAllCaps(false);
        play.setBackgroundColor(Color.rgb(32, 136, 230));
        play.setTextColor(Color.WHITE);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(64));
        lp.topMargin = dp(18);
        root.addView(play, lp);
        play.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (readyToPlay()) launch();
            }
        });

        ScrollView scroll = new ScrollView(this);
        scroll.addView(root);
        setContentView(scroll);
    }

    String displayName(Uri uri) {
        try (android.database.Cursor c = getContentResolver().query(uri, null, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                int nameIndex = c.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (nameIndex >= 0) return c.getString(nameIndex);
            }
        } catch (Exception ignored) {
        }
        String last = uri.getLastPathSegment();
        return last == null ? "game.nsp" : last.substring(last.lastIndexOf('/') + 1);
    }

    void refresh() {
        load();
        for (Option o : options) {
            String v = config.get(o.key);
            for (int k = 0; v != null && k < o.values.length; k++)
                if (o.values[k].equals(v)) o.pick = k;
        }
        updateButtons(getWindow().getDecorView());
        if (frameStepBtn != null) {
            int f = FrameStepDialog.readStep(config);
            frameStepBtn.setText(f + (f == 1 ? t(" cuadro", " frame") : t(" cuadros", " frames")));
        }
        showAddons();
        if (!hasAccess()) {
            status.setText(t("Hace falta el permiso de acceso a todos los archivos para leer los datos del juego.",
                    "All-files access is needed to read the game data."));
            play.setText(t("Dar permiso", "Grant access"));
        } else if (gameUri() != null && !gameReadable()) {
            status.setText(t("No se puede leer el archivo del juego seleccionado: ", "Selected game file cannot be read: ") + gameName());
            play.setText(t("Elegir juego", "Choose game"));
        } else if (gameUri() != null && updateUri() != null && !uriReadable(updateUri())) {
            status.setText(t("No se puede leer la actualización seleccionada: ", "Selected update cannot be read: ") + updateName());
            play.setText(t("Revisar actualización", "Fix update"));
        } else if (gameUri() != null && !hasKeys()) {
            status.setText(t("Falta prod.keys para preparar el juego.", "prod.keys is needed to prepare the game."));
            play.setText(t("Elegir prod.keys", "Choose prod.keys"));
        } else if (gameUri() != null && !prepared()) {
            status.setText(t("Juego listo para preparar: ", "Game ready to prepare: ") + expectedImportKey());
            play.setText(t("Preparar y Jugar", "Prepare & Play"));
        } else if (!hasData()) {
            if (gameUri() == null && dataDir().exists() && !hasFolderData()
                    && (new File(dataDir(), "analysis").exists() || new File(dataDir(), "extract").exists() || new File(dataDir(), "spirv").exists())) {
                status.setText(t("Falta la carpeta exefs (main y sdk) en Almacenamiento interno/" + DATA + " para la versión NCE.",
                        "Missing exefs folder (main and sdk) in Internal storage/" + DATA + " for the NCE version."));
            } else {
                status.setText(t("Elige el archivo .nsp / .xci de tu juego para prepararlo directamente en el teléfono.",
                        "Choose your game's .nsp / .xci to prepare it directly on device."));
            }
            play.setText(t("Elegir juego", "Choose game"));
        } else {
            String summary = gameUri() != null ? gameName()
                    : (configGameNsp() != null ? new File(configGameNsp()).getName() : dataDir().getPath());
            if ((gameUri() != null && updateUri() != null) || (gameUri() == null && configUpdateNsp() != null))
                summary += " + " + t("Actualización", "Update");
            int dlcN = totalDlcCount();
            if (dlcN > 0) summary += " + " + dlcN + " DLC";
            status.setText(t("Datos listos: ", "Data ready: ") + summary);
            play.setText(t("Jugar", "Play"));
        }
    }

    void updateButtons(View v) {
        if (v instanceof Button && v.getTag() instanceof Option) {
            Option o = (Option) v.getTag();
            ((Button) v).setText((es ? o.labelsEs : o.labelsEn)[o.pick]);
        } else if (v instanceof android.view.ViewGroup) {
            android.view.ViewGroup g = (android.view.ViewGroup) v;
            for (int k = 0; k < g.getChildCount(); k++) updateButtons(g.getChildAt(k));
        }
    }

    void tell(String title, String message) {
        new AlertDialog.Builder(this).setTitle(title).setMessage(message).setPositiveButton("OK", null).show();
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (result != RESULT_OK || data == null) return;
        if (request == PICK_GAME && data.getData() != null) {
            onGamePicked(data.getData());
            return;
        }
        if (request == PICK_UPDATE && data.getData() != null) {
            onUpdatePicked(data.getData());
            return;
        }
        if (request == PICK_DLC) {
            onDlcsPicked(data);
            return;
        }
        if (request == PICK_KEYS) {
            onKeysPicked(data);
            return;
        }
        if (request == PICK_DRIVER && data.getData() != null) {
            importDriver(data.getData());
            return;
        }
        if (request == PICK_ICON && data.getData() != null) {
            onIconPicked(data.getData());
            return;
        }
        if (request == PREPARE) {
            refresh();
            return;
        }
    }

    void askAccess() {
        if (Build.VERSION.SDK_INT < 30) {
            requestPermissions(new String[] {
                    android.Manifest.permission.READ_EXTERNAL_STORAGE,
                    android.Manifest.permission.WRITE_EXTERNAL_STORAGE
            }, 100);
            return;
        }
        try {
            startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + getPackageName())));
        } catch (Exception e) {
            startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        refresh();
    }

    static Map<String, String> readConfig(File f) {
        Map<String, String> out = new LinkedHashMap<>();
        if (!f.canRead()) return out;
        try (BufferedReader r = new BufferedReader(new FileReader(f))) {
            for (String line; (line = r.readLine()) != null; ) {
                line = line.trim();
                int eq = line.indexOf('=');
                if (eq > 0) out.put(line.substring(0, eq), line.substring(eq + 1));
            }
        } catch (Exception ignored) {
        }
        return out;
    }

    static boolean writeConfig(File f, Map<String, String> config) {
        try (FileWriter w = new FileWriter(f)) {
            for (Map.Entry<String, String> e : config.entrySet()) w.write(e.getKey() + "=" + e.getValue() + "\n");
            return true;
        } catch (Exception e) {
            return false;
        }
    }

    void load() {
        config.clear();
        config.putAll(readConfig(new File(dataDir(), "config.txt")));
    }

    void save() {
        if (!hasAccess()) return;
        if (!dataDir().exists()) dataDir().mkdirs();
        if (!dataDir().isDirectory()) return;
        load();
        for (String k : new String[] {"net_host", "net_join", "net_wait_s", "net_port", "net_route", "net_delay"})
            config.remove(k);
        for (Option o : options) config.put(o.key, o.values[o.pick]);
        final String rr = config.get("NX_RENDER_RES");
        if ("1080p".equals(rr)) {
            config.put("NX_HANDHELD", "0");
            config.put("resolution", "1080p");
            config.put("NX_RES", "1080p");
        } else if ("480p".equals(rr)) {
            config.put("NX_HANDHELD", "1");
            config.put("resolution", "480p");
            config.put("NX_RES", "480p");
        } else if ("540p".equals(rr)) {
            config.put("NX_HANDHELD", "1");
            config.put("resolution", "540p");
            config.put("NX_RES", "540p");
        } else {
            config.put("NX_HANDHELD", "1");
            config.put("NX_RENDER_RES", "720p");
            config.put("resolution", "720p");
            config.put("NX_RES", "720p");
        }
        for (String k : new String[] {"RENDER_SCALE", "NX_ANISO_MAX", "NX_LOD_BIAS", "NX_SHADOWS"}) config.remove(k);
        if ("1".equals(config.get("NX_GPU_TURBO"))) config.remove("NX_GPU_TURBO");
        // Avatar Legends's logic counts frames (fighting game): always 60 fps.
        config.put("NX_FPS_CAP", "60");
        config.put("NX_STAGING_RING", "1");
        config.put("NX_UPLOAD_RING_MB", "128");
        final String preset = config.get("GRAPHICS");
        if ("low".equals(preset)) config.put("NX_LOD_BIAS", "1");
        else if ("medium".equals(preset)) config.put("NX_LOD_BIAS", "0.5");
        writeConfig(new File(dataDir(), "config.txt"), config);
    }

    int dp(int v) { return Math.round(v * getResources().getDisplayMetrics().density); }
}
