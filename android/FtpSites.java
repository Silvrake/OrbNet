package net.orbnet.mobile;

import android.content.Context;
import android.util.AtomicFile;
import java.io.*;
import java.util.zip.*;
import android.content.SharedPreferences;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import android.util.Base64;
import java.nio.charset.StandardCharsets;
import java.security.KeyStore;
import java.util.UUID;
import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.spec.GCMParameterSpec;
import org.json.*;

// Accessed only by the activity's serial I/O executor. Passwords never go back to WebView.
final class FtpSites {
    private static final String KEY="orbnet.ftp.v1";
    private final SharedPreferences prefs;
    private final File indexDir;
    private JSONArray saved;
    private AtomicFile index(String id){
        return new AtomicFile(new File(indexDir,"ftp-"+UUID.fromString(id)+".idx"));
    }
    void saveIndex(FtpLibrary lib)throws Exception{
        ByteArrayOutputStream compressed=new ByteArrayOutputStream();
        try(DataOutputStream out=new DataOutputStream(new GZIPOutputStream(compressed))){lib.write(out);}
        Cipher cipher=Cipher.getInstance("AES/GCM/NoPadding");
        cipher.init(Cipher.ENCRYPT_MODE,key(true));
        cipher.updateAAD(lib.site.getBytes(StandardCharsets.UTF_8));
        byte[] bytes=cipher.doFinal(compressed.toByteArray());
        AtomicFile file=index(lib.site);
        FileOutputStream out=file.startWrite();
        try{
            out.write(cipher.getIV());out.write(bytes);file.finishWrite(out);
        }catch(Exception e){file.failWrite(out);throw e;}
    }
    FtpLibrary readIndex()throws Exception{
        String id=current().getString("id");
        byte[] bytes=index(id).readFully();
        Cipher cipher=Cipher.getInstance("AES/GCM/NoPadding");
        cipher.init(Cipher.DECRYPT_MODE,key(false),new GCMParameterSpec(128,bytes,0,12));
        cipher.updateAAD(id.getBytes(StandardCharsets.UTF_8));
        byte[] plain=cipher.doFinal(bytes,12,bytes.length-12);
        try(DataInputStream in=new DataInputStream(new GZIPInputStream(new ByteArrayInputStream(plain)))){
            FtpLibrary lib=FtpLibrary.read(in);lib.site=id;return lib;
        }
    }
    private String active="";
    private boolean auto;
    private final FilesClient ftp;
    FtpSites(Context context,FilesClient ftp){
        prefs=context.getSharedPreferences("ftp_sites",Context.MODE_PRIVATE);
        this.ftp=ftp;indexDir=context.getNoBackupFilesDir();
    }
    private SecretKey key(boolean create)throws Exception{
        KeyStore store=KeyStore.getInstance("AndroidKeyStore");
        store.load(null);
        SecretKey k=(SecretKey)store.getKey(KEY,null);
        if(k!=null||!create)return k;
        KeyGenerator g=KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES,"AndroidKeyStore");
        g.init(new KeyGenParameterSpec.Builder(KEY,KeyProperties.PURPOSE_ENCRYPT|KeyProperties.PURPOSE_DECRYPT)
            .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
            .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).build());
        return g.generateKey();
    }
    private void load()throws Exception{
        if(saved!=null)return;
        String data=prefs.getString("data",null);
        if(data==null){saved=new JSONArray();return;}
        Cipher c=Cipher.getInstance("AES/GCM/NoPadding");
        c.init(Cipher.DECRYPT_MODE,key(false),new GCMParameterSpec(128,Base64.decode(prefs.getString("iv",""),Base64.NO_WRAP)));
        JSONObject obj=new JSONObject(new String(c.doFinal(Base64.decode(data,Base64.NO_WRAP)),StandardCharsets.UTF_8));
        saved=obj.getJSONArray("sites");active=obj.optString("active");auto=obj.optBoolean("auto");
    }
    private void persist()throws Exception{
        JSONObject obj=new JSONObject().put("sites",saved).put("active",active).put("auto",auto);
        Cipher c=Cipher.getInstance("AES/GCM/NoPadding");
        c.init(Cipher.ENCRYPT_MODE,key(true));
        byte[] data=c.doFinal(obj.toString().getBytes(StandardCharsets.UTF_8));
        if(!prefs.edit().putString("iv",Base64.encodeToString(c.getIV(),Base64.NO_WRAP))
            .putString("data",Base64.encodeToString(data,Base64.NO_WRAP)).commit())
            throw new java.io.IOException("site storage");
    }
    private int find(String id)throws JSONException{
        for(int i=0;i<saved.length();i++)if(saved.getJSONObject(i).getString("id").equals(id))return i;
        return -1;
    }
    JSONObject summary()throws Exception{
        load();
        JSONArray list=new JSONArray();
        for(int i=0;i<saved.length();i++){
            JSONObject site=new JSONObject(saved.getJSONObject(i).toString());
            site.remove("password");
            list.put(site);
        }
        return new JSONObject().put("sites",list).put("active",active).put("auto",auto);
    }
    JSONObject current()throws Exception{
        load();
        if(active.isEmpty()||!auto)throw new java.io.IOException("not connected");
        JSONObject cfg=new JSONObject(saved.getJSONObject(find(active)).toString());
        if(!cfg.optString("path").startsWith("/"))throw new java.io.IOException("unknown working directory");
        return cfg;
    }
    FtpMedia media(String index,int bufferMB)throws Exception{
        load();
        JSONObject cfg=new JSONObject(saved.getJSONObject(find(active)).toString());
        return new FtpMedia(cfg,ftp.name(index),ftp.size(index),ftp.modified(index),bufferMB);
    }
    JSONObject run(String op,String value)throws Exception{
        load();
        if(op.equals("restore")){
            if(!auto||active.isEmpty()||ftp.alive())return null;
            op="reconnect";value=active;
        }
        if(op.equals("forget")){
            int i=find(value);
            if(i<0)return null;
            saved.remove(i);index(value).delete();
            boolean selected=active.equals(value);
            if(selected){ftp.close();active="";auto=false;}
            persist();
            return selected?new JSONObject():null;
        }
        if(op.equals("exit")){
            auto=false;ftp.close();persist();return new JSONObject();
        }
        JSONObject site;
        boolean fresh=op.equals("ftp");
        if(fresh){
            site=new JSONObject(value);
            String id=UUID.randomUUID().toString();
            for(int i=0;i<saved.length();i++){
                JSONObject old=saved.getJSONObject(i);
                if(old.getString("host").equalsIgnoreCase(site.getString("host"))
                    &&old.getInt("port")==site.getInt("port")&&old.getBoolean("tls")==site.getBoolean("tls")
                    &&old.getString("user").equals(site.getString("user"))){
                    id=old.getString("id");site.put("path",old.optString("path"));break;
                }
            }
            site.put("id",id);
        }else{
            site=saved.getJSONObject(find(op.equals("reconnect")?value:active));
        }
        JSONObject result;
        if(fresh||op.equals("reconnect")){
            result=ftp.command("ftp",site.toString());
            if(fresh){
                int i=find(site.getString("id"));
                if(i<0)saved.put(site);else saved.put(i,site);
            }
            active=site.getString("id");auto=true;
        }else result=ftp.command(op,value);
        if(result.has("path"))site.put("path",result.getString("path"));
        persist();
        return result;
    }
}