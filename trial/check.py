import json,struct,subprocess as sp,sys,glob
for f in sorted(glob.glob(sys.argv[1]+"/*.mp4")):
    j=json.loads(sp.check_output(["ffprobe","-v","error","-count_frames","-show_streams","-of","json",f]))["streams"]
    v=[s for s in j if s["codec_type"]=="video"][0]; a=[s for s in j if s["codec_type"]=="audio"]
    n,d=map(int,v["r_frame_rate"].split("/")); an,ad=map(int,v["avg_frame_rate"].split("/")); per=48000*ad/an
    g=sp.check_output(["ffmpeg","-v","error","-i",f,"-map","0:v","-fps_mode","passthrough","-vf","scale=16:16","-f","rawvideo","-pix_fmt","gray","-"]); fr=[sum(g[i:i+256])/256 for i in range(0,len(g),256)]
    c=sp.check_output(["ffmpeg","-v","error","-i",f,"-map","0:v","-vf","select=eq(n\\,1)","-frames:v","1","-f","rawvideo","-pix_fmt","rgb24","-"])
    out=[f[-5],v["codec_name"],v["profile"],"%sx%s"%(v["width"],v["height"]),v.get("color_space"),v.get("color_transfer"),v.get("color_range"),v["avg_frame_rate"],"frames",len(fr),"start",v["start_time"],"dur",v["duration"],"rgb",tuple(c[3*20+0:3*20+3]),"kbit",v.get("bit_rate","0")[:-3],"flash",[i for i,x in enumerate(fr) if x>200]]
    if a:
        s=sp.check_output(["ffmpeg","-v","error","-i",f,"-map","0:a","-f","s16le","-ac","2","-"]); s=struct.unpack("<%dh"%(len(s)//2),s)
        hot=[i for i in range(len(s)//2) if abs(s[i*2])>6000]; on=[hot[0]]+[y for x,y in zip(hot,hot[1:]) if y-x>2000]
        flash=[i for i,x in enumerate(fr) if x>200]
        out+=["| sound",a[0]["codec_name"],a[0]["sample_rate"],"start",a[0]["start_time"],"samples",len(s)//2,"of",round(len(fr)*per),"click late by samples",[round(o-i*per) for o,i in zip(on,flash)]]
    if a: out+=["first ms peaks",[max(abs(x) for x in s[i*96:(i+4)*96]) for i in range(0,40,4)]]
    print(*out)
