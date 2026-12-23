package net.orbnet.mobile;

import java.util.Locale;
import java.util.regex.Pattern;

/** Checks top-level destinations only. Never inspect query strings or form bodies. */
final class WebGuard {
    private static final Pattern AD_HOST=Pattern.compile(
        "(^|\\.)(doubleclick\\.net|googlesyndication\\.com|googleadservices\\.com|popads\\.net|popcash\\.net|exoclick\\.com|adsterra\\.com|trafficjunky\\.net)$");
    private static final Pattern AD_LABEL=Pattern.compile("(^|\\.)(ads?|adclick|adserver|adservice|popunder|clickads|adtrack)\\.");
    private static final Pattern AD_PATH=Pattern.compile("^/(adclick|ads?/(click|redirect|jump)|popunder|clickout)([./]|$)");
    private static final Pattern RANDOM=Pattern.compile("(?=.*[0-9].*[0-9].*[0-9])(?=.*[a-z].*[a-z].*[a-z])[a-z0-9]{9,}");
    static boolean check(boolean main,String method){
        return main&&"GET".equals(method);
    }
    static String host(String name){
        if(name==null)return "";
        String h=name.toLowerCase(Locale.ROOT);
        return h.endsWith(".")?h.substring(0,h.length()-1):h;
    }
    private static String bare(String host){return host.startsWith("www.")?host.substring(4):host;}
    static String reason(String from,String to,String path,boolean gesture,boolean redirect,boolean strict){
        String src=host(from),dst=host(to);
        if(src.isEmpty()||dst.isEmpty())return null;
        if(path!=null&&AD_PATH.matcher(path.toLowerCase(Locale.ROOT)).find())return "广告跳转路径";
        if(bare(src).equals(bare(dst)))return null;
        if(AD_HOST.matcher(dst).find()||AD_LABEL.matcher(dst).find())return "疑似广告域名";
        if(dst.matches("[0-9.]+")||dst.indexOf(':')>=0)return "跳转到 IP 地址";
        String[] parts=dst.split("\\.");
        if(parts.length>1&&parts[parts.length-2].length()<=63&&RANDOM.matcher(parts[parts.length-2]).matches())return "疑似随机域名";
        if(!gesture&&!redirect)return "自动跨站跳转";
        return strict?"跨站跳转":null;
    }
}
