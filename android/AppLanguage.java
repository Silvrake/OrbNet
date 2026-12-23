package net.orbnet.mobile;

import android.content.Context;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import org.json.JSONObject;

/** Only translate application-owned strings. Never pass URLs, names or plugin data here. */
final class AppLanguage {
    private static final Pattern WORD = Pattern.compile("[一-鿿]+");
    private static volatile JSONObject catalog;
    private static volatile String preference = "auto";
    static boolean english() {
        return "en".equals(preference) || ("auto".equals(preference)
                && !"zh".equals(Locale.getDefault().getLanguage()));
    }
    static String choice() { return preference; }

    static void init(Context context) {
        preference = context.getSharedPreferences("ui", 0).getString("language", "auto");
        if (catalog != null) return;
        try (InputStream in = context.getAssets().open("en.json")) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[4096];
            for (int n; (n = in.read(buf)) != -1;) out.write(buf, 0, n);
            catalog = new JSONObject(out.toString("UTF-8"));
        } catch (Exception e) {
            android.util.Log.e("OrbNet", "Language catalog unavailable", e);
        }
    }
    static void select(Context context, String value) {
        if (!"auto".equals(value) && !"en".equals(value) && !"zh".equals(value)) return;
        context.getSharedPreferences("ui", 0).edit().putString("language", value).apply();
        preference = value;
    }
    static String text(String original) {
        if (!english() || catalog == null) return original;
        Matcher m = WORD.matcher(original);
        StringBuffer out = new StringBuffer();
        while (m.find()) {
            String word = m.group();
            m.appendReplacement(out, Matcher.quoteReplacement(catalog.optString(word, word)));
        }
        m.appendTail(out);
        return out.toString().replace("，", ", ").replace("。", ". ").replace("：", ": ")
                .replace("（", " (").replace("）", ")").replace("、", ", ").replace("？", "?");
    }
}
