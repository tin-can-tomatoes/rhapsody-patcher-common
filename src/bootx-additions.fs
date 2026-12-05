: mdd?
  " /" find-package 0= if 0 exit then
  " model" rot get-package-property if 0 exit then
  drop " PowerMac3,6" comp 0=
;
: rhap-id
  " /" find-device
  " PowerMac3,1" encode-string " model" property
  " PowerMac3,1" encode-string " MacRISC" encode-string encode+
  " Power Macintosh" encode-string encode+ " compatible" property
  device-end
;
: rhap-disp
  " /pci@f0000000/ATY,PheonixParent@10" find-package if
    drop
    " /pci@f0000000/ATY,PheonixParent@10" find-device
    " pci1002,4966" encode-string " pciclass,030000" encode-string encode+
    " display" encode-string encode+ " compatible" property
    device-end
  then
;
: pci-display?
  0
  " /pci@f2000000" find-package 0= if exit then
  child
  begin dup while
    " device_type" 2 pick get-package-property 0= if
      7 < if drop else
        " display" comp 0= if nip -1 swap then
      then
    then
    peer
  repeat
  drop
;
: rhap-sime
  ['] find-device catch if 2drop else
    " Sime" ['] delete-property catch if 2drop then
    device-end
  then
;
: rhap-nosime
  " /pci@f2000000/@12" rhap-sime
  " /pci@f2000000/@13" rhap-sime
  " /pci@f2000000/@14" rhap-sime
  " /pci@f2000000/@15" rhap-sime
  " /pci@f0000000/@10" rhap-sime
;
: rhap-prep
  mdd? if
    rhap-id
    pci-display? 0= if rhap-disp then
    rhap-nosime
    " enet" open-dev drop
  then
;
rhap-prep
