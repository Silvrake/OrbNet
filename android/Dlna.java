package net.orbnet.mobile;

import android.content.Context;
import android.net.*;
import android.net.wifi.WifiManager;
import java.io.*;
import java.net.*;
import java.util.*;
import java.util.concurrent.TimeUnit;
import org.xmlpull.v1.XmlPullParser;
import okhttp3.*;
import static java.nio.charset.StandardCharsets.*;

final class Dlna {
    static final String AV="urn:schemas-upnp-org:service:AVTransport:";
    static final String TARGET="urn:schemas-upnp-org:device:MediaRenderer:1";
    final InetAddress local,peer;
    final String name,type;
    private final HttpUrl endpoint;
    private final OkHttpClient client;
    private Dlna(InetAddress local,InetAddress peer,String name,String type,HttpUrl endpoint,OkHttpClient client){
        this.local=local;this.peer=peer;this.name=name;this.type=type;this.endpoint=endpoint;this.client=client;
    }
    static List<Dlna> find(Context context)throws Exception{
        ConnectivityManager cm=context.getSystemService(ConnectivityManager.class);
        for(Network network:cm.getAllNetworks()){
            NetworkCapabilities caps=cm.getNetworkCapabilities(network);
            LinkProperties props=cm.getLinkProperties(network);
            if(caps==null||props==null||!caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)||!caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN))continue;
            for(LinkAddress link:props.getLinkAddresses())if(link.getAddress() instanceof Inet4Address){
                WifiManager wifi=context.getApplicationContext().getSystemService(WifiManager.class);
                WifiManager.MulticastLock lock=wifi.createMulticastLock("OrbNet:dlna");
                try{lock.acquire();return discover(network,link);}finally{if(lock.isHeld())lock.release();}
            }
        }
        throw new IOException("wifi");
    }
    private static List<Dlna> discover(Network network,LinkAddress link)throws Exception{
        InetAddress local=link.getAddress();
        int mask=-1 << (32-link.getPrefixLength());
        Map<InetAddress,HttpUrl> seen=new LinkedHashMap<>();
        try(DatagramSocket socket=new DatagramSocket(null)){
            network.bindSocket(socket);
            socket.bind(new InetSocketAddress(local,0));socket.setSoTimeout(350);
            for(String target:new String[]{TARGET,AV+"1"}){
                byte[] msg=("M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\nST: "+target+"\r\n\r\n").getBytes(US_ASCII);
                socket.send(new DatagramPacket(msg,msg.length,InetAddress.getByName("239.255.255.250"),1900));
            }
            long end=System.nanoTime()+2600000000L;
            while(System.nanoTime()<end&&seen.size()<16){
                DatagramPacket packet=new DatagramPacket(new byte[8192],8192);
                try{socket.receive(packet);}catch(SocketTimeoutException timeout){continue;}
                InetAddress peer=packet.getAddress();
                if(!(peer instanceof Inet4Address)||peer.equals(local)||peer.isLoopbackAddress()||peer.isMulticastAddress()||
                    (peer.hashCode()&mask)!=(local.hashCode()&mask))continue;
                for(String line:new String(packet.getData(),0,packet.getLength(),ISO_8859_1).split("\r?\n")){
                    if(!line.regionMatches(true,0,"location:",0,9))continue;
                    HttpUrl url=HttpUrl.parse(line.substring(9).trim());
                    if(allowed(url,peer))seen.put(peer,url);
                }
            }
        }
        OkHttpClient client=new OkHttpClient.Builder().socketFactory(network.getSocketFactory()).proxy(java.net.Proxy.NO_PROXY)
            .followRedirects(false).callTimeout(4,TimeUnit.SECONDS).build();
        List<Dlna> list=new ArrayList<>();
        long until=System.nanoTime()+6500000000L;
        for(Map.Entry<InetAddress,HttpUrl> e:seen.entrySet()){
            if(System.nanoTime()>until)break;
            try(Response res=client.newCall(new Request.Builder().url(e.getValue()).build()).execute()){
                if(res.isSuccessful())list.add(describe(local,e.getKey(),e.getValue(),read(res.body().byteStream(),262144),client));
            }catch(Exception ignored){}
        }
        return list;
    }
    private static boolean allowed(HttpUrl u,InetAddress peer){
        return u!=null&&u.scheme().equals("http")&&u.host().equals(peer.getHostAddress())&&u.username().isEmpty()&&u.password().isEmpty();
    }
    static byte[] read(InputStream in,int max)throws IOException{
        ByteArrayOutputStream out=new ByteArrayOutputStream();byte[] buf=new byte[8192];int n;
        while((n=in.read(buf))!=-1){if(out.size()+n>max)throw new IOException();out.write(buf,0,n);}
        return out.toByteArray();
    }
    static Dlna describe(InetAddress local,InetAddress peer,HttpUrl base,byte[] xml,OkHttpClient client)throws Exception{
        String doc=new String(xml,UTF_8);
        if(doc.contains("<!DOCTYPE")||doc.contains("<!ENTITY"))throw new IOException();
        XmlPullParser parser=android.util.Xml.newPullParser();
        parser.setInput(new StringReader(doc));
        String name="",path="",service="";
        for(int event=parser.next();event!=XmlPullParser.END_DOCUMENT;event=parser.next()){
            String tag=parser.getName();
            if(event==XmlPullParser.START_TAG){
                if("friendlyName".equals(tag)&&name.isEmpty())name=parser.nextText().trim();
                if("URLBase".equals(tag)){
                    HttpUrl value=HttpUrl.parse(parser.nextText().trim());
                    if(allowed(value,peer))base=value;
                }
                if("service".equals(tag)){path="";service="";}
                if("serviceType".equals(tag))service=parser.nextText().trim();
                if("controlURL".equals(tag))path=parser.nextText().trim();
            }
            if(event==XmlPullParser.END_TAG&&"service".equals(tag)&&service.matches(AV+"[0-9]+")&&!path.isEmpty()){
                HttpUrl control=base.resolve(path);
                if(allowed(control,peer))return new Dlna(local,peer,name.isEmpty()?"DLNA":name.substring(0,Math.min(60,name.length())),service,control,client);
            }
        }
        throw new IOException();
    }
    private static String escape(String text){return text.replace("&","&amp;").replace("<","&lt;").replace(">","&gt;").replace("\"","&quot;");}
    void command(String action,String arguments)throws IOException{
        String body="<?xml version=\"1.0\" encoding=\"utf-8\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:"+action+" xmlns:u=\""+type+"\"><InstanceID>0</InstanceID>"+arguments+"</u:"+action+"></s:Body></s:Envelope>";
        Request req=new Request.Builder().url(endpoint).header("SOAPACTION","\""+type+"#"+action+"\"")
            .post(RequestBody.create(MediaType.parse("text/xml; charset=utf-8"),body)).build();
        try(Response response=client.newCall(req).execute()){
            if(!response.isSuccessful()||new String(read(response.body().byteStream(),65536),UTF_8).contains(":Fault"))throw new IOException();
        }
    }
    void start(String url,String mime,int position)throws IOException{
        String item="<DIDL-Lite xmlns=\"urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\"><item id=\"1\" parentID=\"0\" restricted=\"1\"><dc:title>OrbNet</dc:title><upnp:class>object.item.videoItem</upnp:class><res protocolInfo=\"http-get:*:"+mime+":*\">"+escape(url)+"</res></item></DIDL-Lite>";
        String uri="<CurrentURI>"+escape(url)+"</CurrentURI>";
        try{command("SetAVTransportURI",uri+"<CurrentURIMetaData>"+escape(item)+"</CurrentURIMetaData>");}
        catch(IOException e){command("SetAVTransportURI",uri+"<CurrentURIMetaData/>");}
        play();
        if(position>=3000)try{
            int t=position/1000;
            command("Seek","<Unit>REL_TIME</Unit><Target>"+String.format(Locale.US,"%02d:%02d:%02d",t/3600,t/60%60,t%60)+"</Target>");
        }catch(IOException ignored){}
    }
    void play()throws IOException{command("Play","<Speed>1</Speed>");}
}
