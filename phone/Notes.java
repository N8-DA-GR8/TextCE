package local.textce;

import android.app.*;
import android.content.*;
import android.os.*;
import android.service.notification.*;
import java.util.*;

/* Collects Google Messages notifications, which include RCS chats. */
public class Notes extends NotificationListenerService {
    static Main app;
    static final Map<String, TreeMap<Long, String>> chats = new HashMap<String, TreeMap<Long, String>>();
    static final Map<String, Notification.Action> actions = new HashMap<String, Notification.Action>();

    public void onListenerConnected() {
        for (StatusBarNotification n : getActiveNotifications()) onNotificationPosted(n);
    }

    public void onNotificationPosted(StatusBarNotification sbn) {
        if (!sbn.getPackageName().equals("com.google.android.apps.messaging")) return;
        Notification n = sbn.getNotification();
        CharSequence title = n.extras.getCharSequence("android.conversationTitle");
        if (title == null) title = n.extras.getCharSequence("android.title");
        Parcelable[] list = n.extras.getParcelableArray("android.messages");
        if (title == null || list == null) return;
        synchronized (Notes.class) {
            for (Parcelable p : list) {
                Bundle m = (Bundle) p;
                if (m.getCharSequence("text") == null) continue;
                add(title.toString(), m.getLong("time"),
                    (m.get("sender") == null ? "1\t" : "0\t") + m.getCharSequence("text"));
            }
            if (n.actions != null)
                for (Notification.Action a : n.actions)
                    if (a.getRemoteInputs() != null) actions.put(title.toString(), a);
        }
        if (app != null) app.changed();
    }

    static synchronized void add(String title, long time, String row) {
        if (!chats.containsKey(title)) chats.put(title, new TreeMap<Long, String>());
        chats.get(title).put(time, row);
    }
    static synchronized List<String> titles() { return new ArrayList<String>(chats.keySet()); }
    static synchronized TreeMap<Long, String> messages(String title) {
        TreeMap<Long, String> t = chats.get(title);
        return t == null ? new TreeMap<Long, String>() : new TreeMap<Long, String>(t);
    }
    static Map.Entry<Long, String> last(String title) { return messages(title).lastEntry(); }

    static synchronized boolean reply(Context context, String title, String text) throws Exception {
        Notification.Action a = actions.get(title);
        if (a == null) return false;
        Intent intent = new Intent();
        Bundle result = new Bundle();
        result.putCharSequence(a.getRemoteInputs()[0].getResultKey(), text);
        RemoteInput.addResultsToIntent(a.getRemoteInputs(), intent, result);
        try { a.actionIntent.send(context, 0, intent); }
        catch (PendingIntent.CanceledException e) { actions.remove(title); return false; }
        add(title, System.currentTimeMillis(), "1\t" + text);
        return true;
    }
}
