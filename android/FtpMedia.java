package net.orbnet.mobile;

import android.media.MediaDataSource;
import java.io.*;
import java.util.concurrent.atomic.AtomicReference;
import org.json.JSONObject;
import org.apache.commons.net.ftp.FTPClient;

// Only the file descriptor and connection details cross activities, in memory.
final class FtpMedia extends MediaDataSource {
    static final AtomicReference<FtpMedia> pending=new AtomicReference<>();
    private final long length;
    private final SplitReader buffer;

    final String coverKey;
    FtpMedia(JSONObject site,String name,long length,long modified,int bufferMB)throws Exception{
        coverKey=Thumbnails.key(site,name,length,modified);
        this.length=length;
        buffer=new SplitReader(length,bufferMB*1024*1024,()->new ReadAhead.Access(){
            private final FilesClient session=new FilesClient();
            @Override public InputStream open(long offset)throws IOException{
                session.close();
                try{
                    FTPClient client=session.login(site,true);
                    client.setRestartOffset(offset);
                    InputStream stream=client.retrieveFileStream(name);
                    if(stream==null)throw new IOException("FTP transfer failed");
                    return stream;
                }catch(Exception e){
                    session.close();
                    throw new IOException("FTP stream unavailable",e);
                }
            }
            public void disconnect(){session.close();}
        });
    }
    String stats(){return buffer.stats();}
    @Override public int readAt(long offset,byte[] out,int dest,int count)throws IOException{
        return buffer.read(offset,out,dest,count);
    }
    @Override public long getSize(){return length;}
    @Override public void close(){buffer.close();}
}
