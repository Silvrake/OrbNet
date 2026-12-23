package net.orbnet.mobile;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.net.HttpURLConnection;
import java.net.Proxy;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.LinkedHashMap;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

final class HlsQuality {
    private static final Pattern RESOLUTION=Pattern.compile("(?:^|,)RESOLUTION=([0-9]+x[0-9]+)(?:,|$)");
    private static final Pattern BANDWIDTH=Pattern.compile("(?:^|,)BANDWIDTH=([0-9]{1,12})(?:,|$)");
    static LinkedHashMap<String,String> read(String root){
        LinkedHashMap<String,String> choices=new LinkedHashMap<>();
        choices.put("自动",root);
        HttpURLConnection conn=null;
        try{
            conn=(HttpURLConnection)new URL(root).openConnection(Proxy.NO_PROXY);
            conn.setInstanceFollowRedirects(false);
            conn.setConnectTimeout(5000);
            conn.setReadTimeout(15000);
            String prefix=root.substring(0,root.lastIndexOf('/')+1);
            String variant=null;
            int index=0;
            try(BufferedReader list=new BufferedReader(new InputStreamReader(conn.getInputStream(),StandardCharsets.UTF_8))){
                for(int count=0;count<65536&&choices.size()<65;count++){
                    String line=list.readLine();
                    if(line==null)break;
                    if(line.startsWith("#EXT-X-STREAM-INF:")){
                        index++;
                        String attributes=line.substring("#EXT-X-STREAM-INF:".length());
                        Matcher resolution=RESOLUTION.matcher(attributes),bandwidth=BANDWIDTH.matcher(attributes);
                        variant=resolution.find()?resolution.group(1):"清晰度 "+choices.size();
                        if(bandwidth.find())variant+=" · "+Long.parseLong(bandwidth.group(1))/1000+" kbps";
                    }else if(variant!=null&&!line.isEmpty()&&!line.startsWith("#")){
                        if(line.startsWith(prefix)&&line.substring(prefix.length()).matches("[a-f0-9]{32}\\.m3u8")){
                            String label=variant;
                            for(int suffix=2;choices.containsKey(label);suffix++)label=variant+" ("+suffix+")";
                            choices.put(label,root.substring(0,root.length()-5)+"-"+index+".m3u8");
                        }
                        variant=null;
                    }
                }
            }
        }catch(java.io.IOException ignored){}
        finally{if(conn!=null)conn.disconnect();}
        return choices;
    }
}
