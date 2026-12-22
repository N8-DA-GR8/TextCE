package local.textce;

import android.app.Activity;
import android.bluetooth.*;
import android.database.*;
import android.graphics.*;
import android.net.Uri;
import android.os.*;
import android.telephony.SmsManager;
import android.widget.TextView;
import java.io.*;
import java.util.*;

public class Main extends Activity {
    static final Uri SMS = Uri.parse("content://sms");
    final Map<String, String> address = new HashMap<String, String>();
    volatile OutputStream out;
    volatile String open;
    volatile boolean searching;
    final Map<String, String> photos = new HashMap<String, String>();
    final Set<String> sent = new HashSet<String>();
    String lastList, lastThread;
    final Map<String, String> names = new HashMap<String, String>();
    final Handler handler = new Handler();
    final Runnable later = new Runnable() { public void run() {
        new Thread() { public void run() { push(); } }.start();
    } };
    void changed() { handler.removeCallbacks(later); handler.postDelayed(later, 600); }
    TextView view;

    public void onCreate(Bundle b) {
        super.onCreate(b);
        view = new TextView(this);
        view.setTextSize(20);
        view.setPadding(40, 80, 40, 40);
        setContentView(view);
        getWindow().addFlags(128); // keep screen on
        requestPermissions(new String[] {"android.permission.BLUETOOTH_CONNECT",
            "android.permission.READ_SMS", "android.permission.SEND_SMS",
            "android.permission.READ_CONTACTS",
            "android.permission.READ_PHONE_STATE", "android.permission.READ_PHONE_NUMBERS"}, 1);
    }

    boolean started;
    public void onRequestPermissionsResult(int r, String[] p, int[] g) {
        if (started) return;
        started = true;
        Notes.app = this;
        new Thread() { public void run() { link(); } }.start();
        getContentResolver().registerContentObserver(Uri.parse("content://mms-sms/"), true,
            new ContentObserver(new Handler()) {
                public void onChange(boolean self) {
                    changed();
                }
            });
    }

    void say(final String s) {
        runOnUiThread(new Runnable() { public void run() { view.setText(s); } });
    }

    void link() {
        while (true) {
            BluetoothSocket sock = null;
            try {
                for (BluetoothDevice d : BluetoothAdapter.getDefaultAdapter().getBondedDevices())
                    if ("TextCE".equals(d.getName()))
                        sock = d.createRfcommSocketToServiceRecord(
                            UUID.fromString("00001101-0000-1000-8000-00805F9B34FB"));
                if (sock == null) throw new IOException("Pair with TextCE in Bluetooth settings");
                say("Connecting...");
                sock.connect();
                out = sock.getOutputStream();
                lastList = lastThread = null;
                sent.clear();
                searching = false;
                say("Connected to calculator");
                push();
                BufferedReader in = new BufferedReader(new InputStreamReader(sock.getInputStream()));
                String line;
                while ((line = in.readLine()) != null) command(line.split("\t", 3));
            } catch (Exception e) {
                say("Not connected: " + e.getMessage());
            }
            out = null;
            open = null;
            try { if (sock != null) sock.close(); Thread.sleep(3000); } catch (Exception e) { }
        }
    }

    synchronized void command(String[] c) {
        if (c[0].equals("O")) { open = c[1]; lastThread = null; thread(); }
        else if (c[0].equals("L")) { open = null; searching = false; lastList = null; list(); }
        else if (c[0].equals("Q")) { open = null; searching = true; search(Integer.parseInt(c[1]), c.length > 2 ? c[2] : ""); }
        else if (c[0].equals("I")) picture(c[1]);
        else if (c[0].equals("S") && c.length == 3) {
            try {
                if (!Notes.reply(this, names.get(c[1]), c[2])) // RCS-capable path first
                    SmsManager.getDefault().sendTextMessage(address.get(c[1]), null, c[2], null, null);
                changed();
            } catch (Exception e) { write("E\tSend failed"); }
        }
    }

    synchronized void push() {
        try { if (!searching) list(); thread(); } catch (Exception e) { say("Error: " + e.getMessage()); }
    }

    void list() {
        Cursor c = getContentResolver().query(SMS,
            new String[] {"thread_id", "address", "body", "read", "date", "type"}, null, null, "date DESC");
        TreeMap<Long, String> rows = new TreeMap<Long, String>(Collections.<Long>reverseOrder());
        Set<String> seen = new HashSet<String>(), used = new HashSet<String>();
        while (seen.size() < 12 && c.moveToNext()) {
            String id = c.getString(0), who = c.getString(1);
            if (who == null || !seen.add(id)) continue;
            String n = name(who), body = c.getString(2), unread = c.getInt(3) == 0 ? "1" : "0";
            long time = c.getLong(4);
            address.put(id, who);
            names.put(id, n);
            used.add(n);
            boolean mine = c.getInt(5) != 1;
            Map.Entry<Long, String> last = Notes.last(n);
            if (last != null && last.getKey() > time + 5000) {
                time = last.getKey();
                body = last.getValue().substring(2);
                unread = last.getValue().startsWith("0") ? "1" : "0";
                mine = last.getValue().startsWith("1");
            }
            TreeMap<Long, String> mms = new TreeMap<Long, String>();
            pictures(id, mms);
            if (!mms.isEmpty() && mms.lastKey() > time + 5000) {
                time = mms.lastKey();
                body = mms.lastEntry().getValue().substring(2);
                if (body.startsWith("\u0001")) body = "Picture";
                mine = mms.lastEntry().getValue().startsWith("1");
                unread = "0";
            }
            if (mine) body = "You: " + body;
            rows.put(time, "C\t" + id + "\t" + clean(n, 20) + "\t" + unread + "\t" + clean(body, 32));
        }
        c.close();
        for (String n : Notes.titles()) {
            Map.Entry<Long, String> last = Notes.last(n);
            if (used.contains(n) || last == null) continue;
            String id = "n" + Integer.toHexString(n.hashCode());
            names.put(id, n);
            rows.put(last.getKey(), "C\t" + id + "\t" + clean(n, 20) + "\t0\t"
                + clean((last.getValue().startsWith("1") ? "You: " : "") + last.getValue().substring(2), 32));
        }
        StringBuilder s = new StringBuilder("LS");
        int count = 0;
        for (String r : rows.values()) if (count++ < 12) s.append('\n').append(r);
        String block = s.append("\nLE").toString();
        if (!block.equals(lastList)) { write(lastList = block); avatars(block); }
    }

    void thread() {
        if (open == null) return;
        TreeMap<Long, String> rows = new TreeMap<Long, String>();
        Set<String> texts = new HashSet<String>();
        String tid = open.startsWith("q") ? find(address.get(open)) : open;
        if (tid != null && address.containsKey(open)) {
            Cursor c = getContentResolver().query(SMS, new String[] {"type", "body", "date"},
                "thread_id=?", new String[] {tid}, "date DESC");
            while (rows.size() < 15 && c.moveToNext()) {
                String text = clean(c.getString(1), 160);
                texts.add(text);
                rows.put(c.getLong(2), (c.getInt(0) == 1 ? "0\t" : "1\t") + text);
            }
            c.close();
        }
        if (tid != null) pictures(tid, rows);
        for (Map.Entry<Long, String> e : Notes.messages(names.get(open)).entrySet()) {
            String text = clean(e.getValue().substring(2), 160);
            if (texts.add(text)) rows.put(e.getKey(), e.getValue().substring(0, 2) + text);
        }
        while (rows.size() > 15) rows.pollFirstEntry();
        StringBuilder s = new StringBuilder("TS\t" + open);
        for (String r : rows.values()) s.append("\nM\t").append(r);
        String block = s.append("\nTE").toString();
        if (!block.equals(lastThread)) write(lastThread = block);
    }

    String find(String number) {
        Cursor c = getContentResolver().query(SMS, new String[] {"thread_id", "address"}, null, null, "date DESC");
        String id = null;
        for (int i = 0; id == null && i < 500 && c.moveToNext(); i++)
            if (android.telephony.PhoneNumberUtils.compare(number, c.getString(1))) id = c.getString(0);
        c.close();
        return id;
    }

    String entry(String number, String name, String photo) {
        String id = "q" + Integer.toHexString(number.hashCode());
        address.put(id, number);
        names.put(id, name);
        photos.put(id, photo);
        return "\nC\t" + id + "\t" + clean(name, 20) + "\t0\t" + clean(number, 32);
    }

    String me() {
        try {
            String n = ((android.telephony.TelephonyManager) getSystemService("phone")).getLine1Number();
            return n == null ? "" : n;
        } catch (Exception e) { return ""; }
    }

    void search(int offset, String q) {
        q = q.trim();
        String want = q.toLowerCase(), digits = q.replaceAll("[^0-9]", ""), own = me();
        boolean number = q.matches("[0-9+() .-]+") && digits.length() >= 3;
        List<String> all = new ArrayList<String>();
        Set<String> seen = new HashSet<String>();
        if (own.length() > 0 && (q.length() == 0 || "me myself".contains(want)
                || (number && own.replaceAll("[^0-9]", "").contains(digits))))
            all.add(entry(own, "Me", null));
        String typed = q.replaceAll("[^0-9+]", "");
        if (number && !android.telephony.PhoneNumberUtils.compare(typed, own)) all.add(entry(typed, typed, null));
        Cursor c = getContentResolver().query(Uri.parse("content://com.android.contacts/data/phones"),
            new String[] {"display_name", "data1", "photo_thumb_uri"}, null, null, "display_name");
        while (all.size() < offset + 12 && c.moveToNext()) {
            String name = c.getString(0), num = c.getString(1);
            if (num == null) continue;
            boolean hit = (name != null && name.toLowerCase().contains(want))
                || (number && num.replaceAll("[^0-9]", "").contains(digits));
            if (hit && seen.add(num.replaceAll("[^0-9+]", ""))) all.add(entry(num, name, c.getString(2)));
        }
        c.close();
        StringBuilder s = new StringBuilder("LS");
        for (int i = offset; i < all.size(); i++) s.append(all.get(i));
        String block = s.append("\nLE").toString();
        write(block);
        avatars(block);
    }

    void avatars(String block) {
        List<String> ids = new ArrayList<String>();
        for (String line : block.split("\n"))
            if (line.startsWith("C\t")) ids.add(line.split("\t")[1]);
        sent.retainAll(ids);
        for (String id : ids) {
            try {
                if (!photos.containsKey(id) && address.containsKey(id)) {
                    Cursor c = getContentResolver().query(Uri.withAppendedPath(
                        Uri.parse("content://com.android.contacts/phone_lookup"), Uri.encode(address.get(id))),
                        new String[] {"photo_thumb_uri"}, null, null, null);
                    photos.put(id, c.moveToFirst() ? c.getString(0) : null);
                    c.close();
                }
                if (photos.get(id) == null || out == null || !sent.add(id)) continue;
                InputStream in = getContentResolver().openInputStream(Uri.parse(photos.get(id)));
                Bitmap b = Bitmap.createScaledBitmap(BitmapFactory.decodeStream(in), 28, 28, true);
                in.close();
                for (int y = 0; y < 28; y++) {
                    ByteArrayOutputStream row = new ByteArrayOutputStream();
                    row.write(("A\t" + id + "\t" + y + "\t").getBytes("US-ASCII"));
                    for (int x = 0; x < 28; x++) {
                        int p = b.getPixel(x, y);
                        boolean outside = (x - 13.5) * (x - 13.5) + (y - 13.5) * (y - 13.5) > 196;
                        row.write(outside ? 255 : 32 + level(p >> 16) * 36 + level(p >> 8) * 6 + level(p));
                    }
                    row.write('\n');
                    out.write(row.toByteArray());
                }
            } catch (Exception e) { sent.remove(id); }
        }
    }

    /* Adds MMS messages (text and pictures) to a thread. MMS dates are in seconds. */
    void pictures(String tid, TreeMap<Long, String> rows) {
        Cursor m = getContentResolver().query(Uri.parse("content://mms"),
            new String[] {"_id", "date", "msg_box"}, "thread_id=?", new String[] {tid}, "date DESC");
        for (int n = 0; n < 15 && m.moveToNext(); n++) {
            long time = m.getLong(1) * 1000;
            String way = m.getInt(2) == 1 ? "0\t" : "1\t";
            Cursor p = getContentResolver().query(Uri.parse("content://mms/part"),
                new String[] {"_id", "ct", "text"}, "mid=?", new String[] {m.getString(0)}, null);
            while (p.moveToNext()) {
                String type = p.getString(1);
                if (type == null) continue;
                if (type.startsWith("image/")) rows.put(time++, way + "\u0001" + p.getString(0));
                else if (type.equals("text/plain") && p.getString(2) != null)
                    rows.put(time++, way + clean(p.getString(2), 160));
            }
            p.close();
        }
        m.close();
    }

    /* Stills go out as 160x120; animated GIFs as up to five 80x60 frames. */
    void picture(String part) {
        try {
            InputStream in = getContentResolver().openInputStream(Uri.parse("content://mms/part/" + part));
            ByteArrayOutputStream all = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            for (int n; (n = in.read(buf)) > 0; ) all.write(buf, 0, n);
            in.close();
            byte[] data = all.toByteArray();
            Movie gif = data.length > 3 && data[0] == 'G' && data[1] == 'I'
                ? Movie.decodeByteArray(data, 0, data.length) : null;
            boolean moving = gif != null && gif.duration() > 0;
            Bitmap still = moving ? null : BitmapFactory.decodeByteArray(data, 0, data.length);
            int w = moving ? 80 : 160, h = w * 3 / 4, frames = moving ? 5 : 1;
            float sw = moving ? gif.width() : still.getWidth(), sh = moving ? gif.height() : still.getHeight();
            float scale = Math.min(w / sw, h / sh);
            ByteArrayOutputStream pix = new ByteArrayOutputStream();
            write("IS\t" + part + "\t" + w + "\t" + frames);
            for (int f = 0; f < frames; f++) {
                Bitmap b = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
                Canvas cv = new Canvas(b);
                cv.drawColor(Color.BLACK);
                cv.translate((w - sw * scale) / 2, (h - sh * scale) / 2);
                cv.scale(scale, scale);
                if (moving) { gif.setTime(gif.duration() * f / frames); gif.draw(cv, 0, 0); }
                else cv.drawBitmap(still, 0, 0, new Paint(Paint.FILTER_BITMAP_FLAG));
                for (int y = 0; y < h; y++) {
                    pix.write('P');
                    pix.write('\t');
                    for (int x = 0; x < w; x++) {
                        int p = b.getPixel(x, y);
                        pix.write(32 + level(p >> 16) * 36 + level(p >> 8) * 6 + level(p));
                    }
                    pix.write('\n');
                }
            }
            if (out != null) out.write(pix.toByteArray()); // one write fills each packet
        } catch (Exception e) { write("E\tCannot load picture"); }
    }

    static int level(int v) { return ((v & 255) * 5 + 127) / 255; }

    String name(String number) {
        try {
            Cursor c = getContentResolver().query(Uri.withAppendedPath(
                Uri.parse("content://com.android.contacts/phone_lookup"), Uri.encode(number)),
                new String[] {"display_name"}, null, null, null);
            String n = c.moveToFirst() ? c.getString(0) : number;
            c.close();
            return n;
        } catch (Exception e) { return number; }
    }

    static String clean(String s, int max) {
        if (s == null) return "";
        s = s.replace('\u2019', '\'').replaceAll("\\s", " ").replaceAll("[^ -~]", "?");
        return s.length() > max ? s.substring(0, max) : s;
    }

    synchronized void write(String s) {
        try { if (out != null) out.write((s + "\n").getBytes("US-ASCII")); }
        catch (IOException e) { out = null; }
    }
}
