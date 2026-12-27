;
; FSBOOT.ASM - the PM-DOS FAT32 boot sector and stage 2, for FSCONV.
; Open Watcom WASM.
;
; TOOLS\BOOTIMG.INC is what BUILD.CMD makes of BOOT\BOOTHD.ASM and
; BOOT2.ASM (BIN2INC) for SYS, and FSCONV takes the same bytes: a
; converted drive boots PM-DOS as a drive SYS has made bootable does,
; or says that it has no system on it.  BOOTIMG.INC brings the FAT12
; and FAT16 sectors along too; they are not used here.
;
; C names its data with a leading underscore and BOOTIMG.INC's labels
; have none, so C reaches them through boot_images:
;
;       +0  the FAT32 boot sector (512 bytes)
;       +4  stage 2
;       +8  stage 2's length in bytes
;
        .386p
        .model  flat

        include pmdos.inc

        .data

        public  _boot_images
_boot_images    dd      offset img_fat32
                dd      offset img_s2
                dd      img_s2_len

        include bootimg.inc

.ERRNZ  img_fat32_len - 512, <the FAT32 boot sector is not one sector>
.ERRE   img_s2_len LE S2_SECTORS * 512, <stage 2 has outgrown S2_SECTORS>

        end
