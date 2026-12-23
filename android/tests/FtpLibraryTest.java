package net.orbnet.mobile;

import java.io.*;
import java.util.*;
import org.apache.commons.net.ftp.*;

public class FtpLibraryTest {
    static void check(boolean ok){if(!ok)throw new AssertionError();}
    public static void main(String[] args)throws Exception{
        FTPClient c=new FTPClient();
        c.connect("127.0.0.1",Integer.parseInt(args[0]));
        check(c.login("qa","temporary"));
        c.enterLocalPassiveMode();
        c.setFileType(FTP.BINARY_FILE_TYPE);
        check(c.makeDirectory("album"));
        check(c.changeWorkingDirectory("album"));
        FtpLibrary job=new FtpLibrary();
        byte[] data=new byte[618133];new Random(9).nextBytes(data);
        check(job.upload(c,"sample.MP4",data.length,new ByteArrayInputStream(data),s->{}));
        check(!job.upload(c,"sample.MP4",0,new ByteArrayInputStream(new byte[0]),s->{}));
        ByteArrayOutputStream copied=new ByteArrayOutputStream();
        check(c.retrieveFile("sample.MP4",copied)&&Arrays.equals(copied.toByteArray(),data));
        check(c.changeToParentDirectory());
        check(job.upload(c,"photo.JpG",0,new ByteArrayInputStream(new byte[0]),s->{}));
        check(job.upload(c,"notes.txt",0,new ByteArrayInputStream(new byte[0]),s->{}));
        job.scan(c,s->{});
        check(job.dirs==2&&job.items.size()==2&&job.items.get(0).kind.equals("image")&&job.items.get(1).kind.equals("video"));
        ByteArrayOutputStream encoded=new ByteArrayOutputStream();
        job.write(new DataOutputStream(encoded));
        FtpLibrary restored=FtpLibrary.read(new DataInputStream(new ByteArrayInputStream(encoded.toByteArray())));
        check(restored.items.size()==2&&restored.dirs==2&&restored.root.equals("/"));
        FtpLibrary.Entry clip=restored.items.get(1);
        check(clip.name.equals("sample.MP4")&&clip.size==data.length&&clip.dir.equals("/album"));
        check(c.changeWorkingDirectory(clip.dir)&&c.listFiles(clip.name).length==1);
        check(c.changeToParentDirectory());
        FTPClient transientFailure=new FTPClient(){
            int reads;
            public String printWorkingDirectory(){return "/";}
            public boolean changeWorkingDirectory(String path){return true;}
            public int getReplyCode(){return reads==1?425:226;}
            public FTPFile[] listFiles(){
                reads++;
                FTPFile f=new FTPFile();f.setName("图.JPEG");f.setType(FTPFile.FILE_TYPE);
                return reads==1?new FTPFile[0]:new FTPFile[]{f};
            }
        };
        FtpLibrary retry=new FtpLibrary();
        retry.scan(transientFailure,s->{});
        check(retry.retries==1&&retry.recovered==1&&retry.items.size()==1&&retry.skipped==0);
        String folder="nested-long-directory-0123456789";
        String nested="";
        for(int i=0;i<5;i++){
            check(c.makeDirectory(folder)&&c.changeWorkingDirectory(folder));
            nested+="/"+folder;
        }
        check(job.upload(c,"nested.MOV",0,new ByteArrayInputStream(new byte[0]),s->{}));
        check(c.changeWorkingDirectory("/"));
        FtpLibrary deep=new FtpLibrary();deep.scan(c,s->{});
        check(deep.items.size()==3&&deep.segmented>0&&deep.skipped==0);
        check(nested.equals(FtpLibrary.enterParts(c,nested)));
        check(c.changeWorkingDirectory("/"));
        FTPClient mismatchedReply=new FTPClient(){
            int reads;
            public String printWorkingDirectory(){return reads==0?"/":null;}
            public int getReplyCode(){return reads==1?226:250;}
            public boolean changeWorkingDirectory(String path){if(!path.equals("/"))reads++;return true;}
            public FTPFile[] listFiles(){
                reads++;
                FTPFile folder=new FTPFile();folder.setName("album");folder.setType(FTPFile.DIRECTORY_TYPE);
                return new FTPFile[]{folder};
            }
        };
        FtpLibrary repaired=new FtpLibrary();
        repaired.scan(mismatchedReply,s->{},()->c);
        check(repaired.reconnects==1&&repaired.items.size()==1&&repaired.skipped==0);
        check(c.changeWorkingDirectory("/"));
        FtpLibrary cancel=new FtpLibrary();
        try{cancel.upload(c,"cancel.bin",data.length,new ByteArrayInputStream(data),s->cancel.cancelled=true);
            throw new AssertionError("cancel ignored");
        }catch(IOException expected){}
        for(String name:c.listNames())check(!name.endsWith(".part")&&!name.equals("cancel.bin"));
        check(!FtpLibrary.safe("..")&&!FtpLibrary.safe("dir/file")&&!FtpLibrary.safe("a\r\n"));
        c.disconnect();System.out.println("FTP upload, collision, readback, cancellation and scan passed");
    }
}
