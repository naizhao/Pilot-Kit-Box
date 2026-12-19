import tempfile
import struct
import subprocess
import unittest
from pathlib import Path

from tools.firmware_release import prepare_v5_sd_bundle as bundle
from tools import cc13_ccfg
from . import test_prepare_esp32p4_release as fixtures


class V5BundleIdentityTest(unittest.TestCase):
    def test_actual_identity_is_unique_and_build_is_nonzero(self):
        marker=b"PK_FW_IDENTITY_V1|rp2040|v5|v0.1.0|1|v5.0.0\0"
        identity=bundle.image_identity(b"prefix"+marker+b"suffix", "rp2040")
        self.assertEqual(identity["version"],"0.1.0")
        self.assertEqual(identity["build"],1)
        self.assertEqual(identity["min_p4"],"5.0.0")
        self.assertEqual(bundle.image_identity(b"PK_FW_IDENTITY_V1|\0"+marker,"rp2040"),identity)
        self.assertEqual(bundle.image_identity(b"PK_FW_IDENTITY_V1|%s|v5|%s|%u|%s\0"+marker,"rp2040"),identity)
        with self.assertRaises(ValueError):
            bundle.image_identity(marker+b"PK_FW_IDENTITY_V1|cc1312r|v5|0.2.0|1|5.0.0\0","rp2040")
        for invalid in [marker+marker,marker.replace(b"|1|",b"|0|"),
                        marker.replace(b"|1|",b"|4294967296|"),
                        marker.replace(b"|v5|",b"|v4|"),marker[:-1],
                        marker.replace(b"|rp2040|",b"|p4|")]:
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                bundle.image_identity(invalid,"rp2040")

    def test_v5_ccfg_strict_rule_does_not_change_legacy(self):
        image=bytearray(b"\xff"*0x58000)
        image[0x57fd8:0x57fdc]=(0xc5ff0dc5).to_bytes(4,"little")
        self.assertEqual(cc13_ccfg.problems(image),[])
        self.assertTrue(cc13_ccfg.v5_problems(image))
        image[0x57fec:0x57ff0]=bytes(4)
        self.assertEqual(cc13_ccfg.v5_problems(image),[])
        self.assertTrue(cc13_ccfg.v5_problems(image[:-1]))
        self.assertTrue(cc13_ccfg.v5_problems(image+b"\0"))
        for shift in (24,16,8,0):
            bad=bytearray(image);word=int.from_bytes(bad[0x57fd8:0x57fdc],"little")
            bad[0x57fd8:0x57fdc]=(word^(1<<shift)).to_bytes(4,"little")
            self.assertTrue(cc13_ccfg.v5_problems(bad))
        self.assertEqual(cc13_ccfg.problems(image[:0x57fdc]),[])


class V5BundleAssemblyTest(unittest.TestCase):
    def inputs(self, root):
        p4=fixtures.V5ReleaseFoundationTest().v5_build(root)
        app=p4/"pilot_kit_box.bin"
        rp=root/"rp";rp.mkdir()
        (rp/"CMakeCache.txt").write_text("PK_RF_FRONTEND:STRING=v5\n")
        raw=b"bootPK_RF_FRONTEND=v5\0PK_FW_IDENTITY_V1|rp2040|v5|0.1.0|1|5.0.0\0"+bytes(700)
        (rp/"adsb1090.bin").write_bytes(raw)
        image=raw+bytes((-len(raw))%256);count=len(image)//256
        (rp/"adsb1090.uf2").write_bytes(b"".join(
            struct.pack("<8I",0x0a324655,0x9e5d5157,0x2000,0x10000000+n*256,256,n,count,0xe48bff56)+
            image[n*256:(n+1)*256]+bytes(220)+struct.pack("<I",0x0ab16f30) for n in range(count)))
        cc=root/"cc.bin";data=bytearray(b"\xff"*0x58000)
        marker=b"PK_FW_IDENTITY_V1|cc1312r|v5|0.2.0|1|5.0.0\0"
        data[0x1000:0x1000+len(marker)]=marker
        data[0x57fd8:0x57fdc]=(0xc5ff0dc5).to_bytes(4,"little")
        data[0x57fec:0x57ff0]=bytes(4);cc.write_bytes(data)
        db=root/"db.bin";db.write_bytes(b"database-fixture")
        return p4,rp,cc,db

    def test_bundle_paths_hashes_metadata_and_no_overwrite(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);sources=self.inputs(root);output=root/"sdcard"
            identity=bundle.prepare_bundle(*sources,output)
            self.assertEqual(identity,bundle.verify_bundle(output))
            self.assertEqual({str(p.relative_to(output)) for p in output.rglob("*") if p.is_file()},
                             {str(p) for p in bundle.HASHED_FILES}|{"SHA256SUMS"})
            manifest=(output/bundle.MANIFEST_PATH).read_text()
            self.assertEqual(len(manifest.splitlines()),3)
            self.assertNotIn(".uf2",manifest)
            self.assertNotIn("pk_actdb",manifest)
            self.assertIn("firmware.bin 5.0.0 1 5.0.0 ",manifest)
            with self.assertRaises(FileExistsError):bundle.prepare_bundle(*sources,output)
            self.assertEqual((output/bundle.MANIFEST_PATH).read_text(),manifest)
            app=output/"update/firmware.bin";app.write_bytes(app.read_bytes()+b"corrupt")
            with self.assertRaises(ValueError):bundle.verify_bundle(output)

    def test_corrupt_profile_build_ccfg_and_compatibility_refuse_output(self):
        for old,new in [(b"|v5|",b"|v4|"),(b"|1|",b"|0|"),(b"|5.0.0\0",b"|5.1.0\0")]:
            with self.subTest(old=old,new=new),tempfile.TemporaryDirectory() as tmp:
                root=Path(tmp);p4,rp,cc,db=self.inputs(root)
                cc.write_bytes(cc.read_bytes().replace(old,new))
                with self.assertRaises(ValueError):bundle.prepare_bundle(p4,rp,cc,db,root/"sdcard")
                self.assertFalse((root/"sdcard").exists())
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);p4,rp,cc,db=self.inputs(root);raw=bytearray(cc.read_bytes())
            raw[0x57fec]=255;cc.write_bytes(raw)
            with self.assertRaises(ValueError):bundle.prepare_bundle(p4,rp,cc,db,root/"sdcard")
            self.assertFalse((root/"sdcard").exists())

    def test_manifest_grammar_boundaries(self):
        valid="firmware.bin v5.0.0 1 5.0.0 "+"AB"*32
        self.assertEqual(bundle.parse_manifest("  # note\r\n\r\n"+valid+"\r\n")["firmware.bin"]["sha256"],"ab"*32)
        for invalid in [valid+" extra",valid+"\n"+valid,valid.replace("firmware.bin","../firmware.bin"),
                        valid.replace("firmware.bin","unknown.bin"),valid.replace("v5.0.0","v5.00.0"),
                        valid.replace("v5.0.0","v65536.0.0"),valid.replace(" 1 "," 01 "),
                        valid.replace(" 1 "," 0 "),valid.replace(" 1 "," 4294967296 "),
                        valid.replace("AB"*32,"zz"*32),valid+" # comment","# 中文\n"+valid]:
            with self.subTest(invalid=invalid),self.assertRaises(ValueError):bundle.parse_manifest(invalid)


class CManifestConsumerTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.scratch=tempfile.TemporaryDirectory(prefix="pk-manifest-consumer-")
        directory=Path(cls.scratch.name)
        source=directory/"consumer.c"
        source.write_text(r'''#include "pk_fw_manifest.h"
#include <stdio.h>
#include <stdlib.h>
int main(int argc,char **argv){
 if(argc<2||argc>3)return 3;
 FILE *f=fopen(argv[1],"rb");if(!f)return 3;
 char text[65536];size_t n=fread(text,1,sizeof text,f);int extra=fgetc(f);
 if(ferror(f)||extra!=EOF){fclose(f);return 3;}fclose(f);
 unsigned start=argc==3?(unsigned)atoi(argv[2]):0,end=argc==3?start+1:3;
 for(unsigned i=start;i<end;i++){
  pk_fw_manifest_entry_t e;
  if(pk_fw_manifest_find(text,n,(uint8_t)i,&e)!=PK_FW_MANIFEST_ENTRY)return 2;
  printf("%u %u.%u.%u %lu %u.%u.%u ",i,e.version.major,e.version.minor,e.version.patch,
   (unsigned long)e.version.build,e.min_p4.major,e.min_p4.minor,e.min_p4.patch);
  for(unsigned k=0;k<32;k++)printf("%02x",e.sha256[k]);puts("");
 }
 return 0;
}
''')
        cls.executable=directory/"consumer"
        subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror",
            "-Ifirmware/main","-Ifirmware/components/adsb_link_codec",str(source),
            "firmware/main/pk_fw_manifest.c","-o",str(cls.executable)],check=True,capture_output=True)

    @classmethod
    def tearDownClass(cls):
        cls.scratch.cleanup()

    def test_generated_bundle_is_consumed_by_actual_c_parser(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);sources=V5BundleAssemblyTest().inputs(root);output=root/"sdcard"
            bundle.prepare_bundle(*sources,output)
            manifest=output/bundle.MANIFEST_PATH
            parsed=bundle.parse_manifest(manifest.read_bytes().decode("ascii"))
            result=subprocess.run([str(self.executable),str(manifest)],check=True,capture_output=True,text=True)
            expected=[]
            for component,name in enumerate(bundle.AUTOMATIC_FILES):
                entry=parsed[name]
                expected.append(f"{component} {entry['version']} {entry['build']} {entry['min_p4']} {entry['sha256']}")
            self.assertEqual(result.stdout.splitlines(),expected)
            manifest.write_bytes((" # comment\r\n\r\n"+manifest.read_text().replace("\n","\r\n")).encode("ascii"))
            subprocess.run([str(self.executable),str(manifest)],check=True,capture_output=True)

    def test_python_and_c_reject_the_same_invalid_lines(self):
        valid="firmware.bin 5.0.0 1 5.0.0 "+"ab"*32
        bad=[valid+" extra",valid+"\n"+valid,valid.replace("firmware.bin","../firmware.bin"),
             valid.replace("5.0.0 1", "5.00.0 1"),valid.replace(" 1 "," 0 "),
             valid.replace(" 1 "," 4294967296 "),valid+" # inline",valid+"\v",valid+"\f",valid+"\r\r",
             "# DEL\x7f\n"+valid,"# NUL\0\n"+valid]
        with tempfile.TemporaryDirectory() as tmp:
            manifest=Path(tmp)/"manifest.txt"
            for text in bad:
                with self.subTest(text=text):
                    with self.assertRaises(ValueError):bundle.parse_manifest(text)
                    manifest.write_bytes(text.encode("ascii"))
                    result=subprocess.run([str(self.executable),str(manifest),"0"],capture_output=True)
                    self.assertNotEqual(result.returncode,0)


if __name__ == "__main__":
    unittest.main()
