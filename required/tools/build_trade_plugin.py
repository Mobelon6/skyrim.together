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
PEER,QUEST,BRANCH,TOPIC,INFO=range(0x0100083b,0x01000840)
def u32(value):
    return struct.pack('<I',value)
def dialogue():
    # Skyrim SE record layouts per xEdit wbDefinitionsTES5. No vanilla overrides.
    faction=record(b'FACT',0,PEER,sub(b'EDID',b'STMRemotePeerFaction\0')+sub(b'DATA',u32(1))+sub(b'RNAM',u32(0)))
    quest=record(b'QUST',0,QUEST,sub(b'EDID',b'STMPeerDialogue\0')+
        sub(b'DNAM',struct.pack('<HBBII',0x8011,50,0xff,0,0))+sub(b'NEXT',b'')+sub(b'ANAM',u32(0)))
    branch=record(b'DLBR',0,BRANCH,sub(b'EDID',b'STMPeerTradeBranch\0')+
        sub(b'QNAM',u32(QUEST))+sub(b'TNAM',u32(0))+sub(b'DNAM',u32(1))+sub(b'SNAM',u32(TOPIC)))
    topic=record(b'DIAL',0,TOPIC,sub(b'EDID',b'STMPeerTradeTopic\0')+
        sub(b'FULL','Обменяться'.encode()+b'\0')+sub(b'PNAM',struct.pack('<f',50))+
        sub(b'BNAM',u32(BRANCH))+sub(b'QNAM',u32(QUEST))+sub(b'DATA',u32(0))+
        sub(b'SNAM',b'CUST')+sub(b'TIFC',u32(1)))
    # Subject.GetInFaction(STMRemotePeerFaction) == 1. Silent Goodbye leaves
    # the dialogue before either side asks Skyrim for ContainerMenu.
    condition=struct.pack('<IfIIIIII',0,1.0,71,PEER,0,0,0,0xffffffff)
    info=record(b'INFO',0,INFO,sub(b'ENAM',struct.pack('<HH',0x801,0))+
        sub(b'TPIC',u32(TOPIC))+sub(b'PNAM',u32(0))+sub(b'CNAM',bytes(1))+
        sub(b'TRDT',bytes(12)+bytes([1])+bytes(11))+sub(b'NAM1',b'\0')+
        sub(b'NAM2',b'\0')+sub(b'NAM3',b'\0')+sub(b'CTDA',condition)+
        sub(b'RNAM','Обменяться'.encode()+b'\0'))
    return (group(0,b'FACT',faction),group(0,b'DIAL',topic+group(7,TOPIC,info)),
            group(0,b'QUST',quest),group(0,b'DLBR',branch))

def make():
    factions,topics,quests,branches=dialogue()
    header=sub(b'HEDR',struct.pack('<fII',1.7,77,0x840))+sub(b'CNAM',b'Skyrim Together\0')+sub(b'MAST',b'Skyrim.esm\0')+sub(b'DATA',bytes(8))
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
    return record(b'TES4',0x200,0,header)+group(0,b'GLOB',globals_)+factions+group(0,b'CONT',container+escrow+personal)+cells+topics+quests+group(0,b'FLST',bindings)+branches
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
    assert total==77
    assert set(found)==set(range(0x01000800,0x01000840))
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
    assert found[PEER][0]==b'FACT' and found[QUEST][0]==b'QUST'
    assert found[BRANCH][2][b'SNAM']==u32(TOPIC) and found[BRANCH][2][b'DNAM']==u32(1)
    assert found[TOPIC][2][b'QNAM']==found[BRANCH][2][b'QNAM']==u32(QUEST)
    assert found[TOPIC][2][b'BNAM']==u32(BRANCH)
    assert found[TOPIC][2][b'FULL']=='Обменяться'.encode()+b'\0'
    assert found[PEER][2][b'RNAM']==u32(0)
    assert found[INFO][2][b'TPIC']==u32(TOPIC)
    assert found[INFO][2][b'RNAM']==found[TOPIC][2][b'FULL']
    assert found[INFO][3][-1]==(7,TOPIC)
    assert struct.unpack('<IfIIIIII',found[INFO][2][b'CTDA'])==(0,1,71,PEER,0,0,0,0xffffffff)
    assert found[INFO][2][b'ENAM'][0]&1
if __name__=='__main__':
    data=make()
    verify(data)
    path=Path(sys.argv[1])
    path.write_bytes(data)
    seq=path.parent/'Seq'/(path.stem+'.seq')
    seq.parent.mkdir(exist_ok=True)
    seq.write_bytes(u32(QUEST))
