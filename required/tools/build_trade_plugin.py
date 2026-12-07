"""Generate compatibility records and native local trade containers, preserving existing FormIDs."""
import struct
import sys
from pathlib import Path
def sub(tag, value):
    return tag + struct.pack('<H', len(value)) + value
def record(tag, flags, form, data):
    return struct.pack('<4sIIIIHH',tag,len(data),flags,form,0,44,0)+data
def group(kind,label,data):
    if isinstance(label,int):label=struct.pack('<I',label)
    return struct.pack('<4sI4sIII',b'GRUP',24+len(data),label,kind,0,0)+data
def make():
    header=sub(b'HEDR',struct.pack('<fII',1.7,67,0x83b))+sub(b'CNAM',b'Skyrim Together\0')+sub(b'MAST',b'Skyrim.esm\0')+sub(b'DATA',bytes(8))
    globals_=b''
    names=('STRTradeStreamLow','STRTradeStreamMiddle','STRTradeStreamHigh','STRTradeCursor',
           'STRCampaignCampaignLow','STRCampaignCampaignMiddle','STRCampaignCampaignHigh','STRCampaignCharacterLow','STRCampaignCharacterMiddle','STRCampaignCharacterHigh','STRCampaignRevisionLow','STRCampaignRevisionHigh','STRCampaignTagLow','STRCampaignTagMiddle','STRCampaignTagHigh','STRCampaignSchema')
    for i,name in enumerate(names):
        globals_+=record(b'GLOB',0,0x01000800+i,sub(b'EDID',name.encode()+b'\0')+sub(b'FNAM',b'f')+sub(b'FLTV',bytes(4)))
    for i in range(32):
        name=f'STRDragonSoulReceipt{i:02d}'
        globals_+=record(b'GLOB',0,0x01000813+i,sub(b'EDID',name.encode()+b'\0')+sub(b'FNAM',b'f')+sub(b'FLTV',bytes(4)))
    # Explicit, append-only receipt fields for DA01's two possible rewards.
    for i,name in enumerate(('STRUniqueAzuraReward','STRUniqueBlackStarReward')):
        globals_+=record(b'GLOB',0,0x01000833+i,sub(b'EDID',name.encode()+b'\0')+sub(b'FNAM',b'f')+sub(b'FLTV',bytes(4)))
    # Append only: the existing trade, identity and reward IDs are unchanged.
    globals_+=record(b'GLOB',0,0x01000835,sub(b'EDID',b'STRConstructionMaterialCursor\0')+sub(b'FNAM',b'f')+sub(b'FLTV',bytes(4)))
    # Empty local-only display chest, never placed in an accessible game cell.
    base,cell,ref=0x01000810,0x01000811,0x01000812
    container=record(b'CONT',0,base,sub(b'EDID',b'STRTradeDisplayChest\0')+sub(b'OBND',bytes(12))+sub(b'FULL','Обмен'.encode('utf-8')+b'\0')+sub(b'COCT',bytes(4))+sub(b'DATA',struct.pack('<Bf',0,0.0)))
    room=record(b'CELL',0,cell,sub(b'EDID',b'STRTradeDisplayCell\0')+sub(b'DATA',b'\x01\x00'))
    chest=record(b'REFR',0x400,ref,sub(b'NAME',struct.pack('<I',base))+sub(b'DATA',bytes(24)))
    # Separate actual contributions from the scratch menu projection.
    # Persistent REFR, empty non-respawning CONT, same inaccessible cell.
    escrow_base,escrow_ref=0x01000836,0x01000837
    escrow=record(b'CONT',0,escrow_base,sub(b'EDID',b'STMTradeEscrowChest\0')+
        sub(b'OBND',bytes(12))+sub(b'FULL','Вклады обмена'.encode('utf-8')+b'\0')+
        sub(b'COCT',bytes(4))+sub(b'DATA',struct.pack('<Bf',0,0.0)))
    escrow_ref_record=record(b'REFR',0x400,escrow_ref,sub(b'NAME',struct.pack('<I',escrow_base))+
        sub(b'DATA',bytes(24)))
    # D-10: one actual local ESS inventory, separate from trade escrow.
    # An empty FormList stores only native references added by the player.
    # Do not place game items, vendor data or assignment defaults in the ESP.
    personal_base,personal_ref,bindings_form=0x01000838,0x01000839,0x0100083a
    personal=record(b'CONT',0,personal_base,sub(b'EDID',b'STMPersonalStorageChest\0')+
        sub(b'OBND',bytes(12))+sub(b'FULL','Личное хранилище'.encode('utf-8')+b'\0')+
        sub(b'COCT',bytes(4))+sub(b'DATA',struct.pack('<Bf',0,0.0)))
    personal_ref_record=record(b'REFR',0x400,personal_ref,sub(b'NAME',struct.pack('<I',personal_base))+
        sub(b'DATA',bytes(24)))
    bindings=record(b'FLST',0,bindings_form,sub(b'EDID',b'STMPersonalStorageBindings\0'))
    children=group(6,cell,group(8,cell,chest+escrow_ref_record+personal_ref_record))
    cells=group(0,b'CELL',group(2,(cell&0xffffff)%10,group(3,((cell&0xffffff)//10)%10,room+children)))
    return record(b'TES4',0x200,0,header)+group(0,b'GLOB',globals_)+group(0,b'CONT',container+escrow+personal)+cells+group(0,b'FLST',bindings)
def verify(data):
    # Check generated group structure, unique forms, old display identity,
    # and the distinct persistent escrow before packaging.
    found={}
    total=0
    def visit(start,end,parents=()):
        nonlocal total
        while start<end:
            assert start+24<=end
            tag,size=struct.unpack_from('<4sI',data,start)
            stop=start+(size if tag==b'GRUP' else size+24)
            assert start+24<=stop<=end
            if tag==b'GRUP':
                total+=1
                label,kind=struct.unpack_from('<II',data,start+8)
                visit(start+24,stop,parents+((kind,label),))
            elif tag!=b'TES4':
                total+=1
                flags,form=struct.unpack_from('<II',data,start+8)
                assert form not in found
                fields={}
                pos=start+24
                while pos<stop:
                    name,length=struct.unpack_from('<4sH',data,pos)
                    assert pos+6+length<=stop
                    fields[name]=data[pos+6:pos+6+length]
                    pos+=6+length
                assert pos==stop
                found[form]=(tag,flags,fields,parents)
            start=stop
        assert start==end
    visit(0,len(data))
    assert total==67
    assert set(found)==set(range(0x01000800,0x0100083b))
    for base,ref in ((0x01000810,0x01000812),(0x01000836,0x01000837),(0x01000838,0x01000839)):
        b=found[base]
        r=found[ref]
        assert b[0]==b'CONT' and b[2][b'COCT']==bytes(4) and b[2][b'DATA']==struct.pack('<Bf',0,0.0)
        assert r[0]==b'REFR' and r[1]&0x400 and r[2][b'NAME']==struct.pack('<I',base)
        assert r[3][-2:]==((6,0x01000811),(8,0x01000811))
    assert found[0x01000811][0]==b'CELL'
    bindings=found[0x0100083a]
    assert bindings[0]==b'FLST' and set(bindings[2])=={b'EDID'}
    assert bindings[2][b'EDID']==b'STMPersonalStorageBindings\0'
    assert bindings[3][-1]==(0,int.from_bytes(b'FLST','little'))
if __name__=='__main__':
    data=make()
    verify(data)
    Path(sys.argv[1]).write_bytes(data)
