"""Build the co-op RomFS overlay (SAVAGEWIND_ROMFS_OVERLAY) from the player's own game files.

Adds Dm_CoopLink: a cutscene-style puppet (profile DemoNPC, no physics, AI DemoDummy) that uses Link's model and the
player's animation sequences, for showing the other player. Moved by the runtime writing its matrix (runtime/coop.c).
Test variants, one change at a time from the working Dm_PlayerStole2 (paraglider cloth puppet):
  Dm_CoopTestA  = Dm_PlayerStole2 renamed
  Dm_CoopTestB  = A with Link's model list (no player animations)
  Dm_CoopLink   = B with the player's AS list and AS files

Usage: python build_overlay.py [--play] [--game <extracted
omfs>] [--out <overlay dir>]
  --play  only Dm_CoopLinkE, the avatar the co-op build uses (what a player needs; the default builds every test variant)
Default output: local/overlay/ next to this script (never shipped: it is made of game data; each player builds it from their own
files). Needs Python with oead (pip install oead).
ResourceSizeTable entries for the new packs are added by the runtime (runtime/services/fs.c rstb_overlay).
"""
import argparse
import os
import re
import shutil
import sys
import time
import zlib

import oead

# (2026-11-30) The co-op launcher shows a determinate progress bar: every stage prints one machine-readable line
# "PROGRESS <0..100> <text>" (flushed) that the launcher reads from the setup log. Human-readable output is unchanged.
_PROGRESS_T0 = time.time()
# (2026-12-04, GitHub #32: "Setting up stuck at 3%") the log is a file, so Python kept every other line in its buffer
# until the next PROGRESS line: a setup stopped while it hung left nothing after "PROGRESS 3", not where it was. Each
# line now goes to the log when printed.
try:
    sys.stdout.reconfigure(line_buffering=True)
    sys.stderr.reconfigure(line_buffering=True)
except (AttributeError, ValueError):
    pass


_PROGRESS_LAST = 0
# (2026-12-02, user report: progress bar kept looping) link_mods runs once per character look plus once for world mods;
# each pass used to restart at 85%. The passes now share 85..99 (_MOD_SPAN, set by the caller) and the bar never goes
# back (a later stage that prints a lower number keeps the bar where it is, with its new text).
_MOD_SPAN = (85.0, 99.0, '')


def progress(pct, text=''):
    global _PROGRESS_LAST
    pct = max(_PROGRESS_LAST, max(0, min(100, int(pct))))
    _PROGRESS_LAST = pct
    print(f'PROGRESS {pct} {text}', flush=True)

# (the portable Python in py\ has a ._pth file: the script's own folder is not on the path there, 2026-11-17)
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from astree_tables import write_tables
from look_clips import GP_REL, anim_set_sizes, apply_deepmerge_sarc, bnp_deepmerge, enable_disabled_clips, find_anim_sets, _addres_anims

GAME = r'C:\Savage Wind\extracted\romfs'
# (2026-11-20) Each avatar / puppet actor's own heap (ActorInfo instSize) x HEAP_SCALE. With 3 players the second
# extra avatar's animation setup got a null block from its heap and host + guests crashed (a three-player rejoin test);
# x2 passed. Cost ~2 MB per drawn avatar. COOP_HEAP_SCALE=1 restores the old sizes.
# (2026-11-21) x2 still crashed the same way 3 times in the 11-20 evening play (avatar/armor/horse puppet created right
# after a shrine load: AS node allocation from the actor's heap returned null): x3, and the horse puppets get it too.
HEAP_SCALE = float(os.environ.get('COOP_HEAP_SCALE', '3'))
OVERLAY_VERSION = '2026-12-22-carryballs'  # written to coop_overlay_version.txt; play_coop.ps1 expects the same text
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'local', 'overlay')


# Single-clip AS for the avatar (name, clip in Player_Animation); names must match runtime/coop.c coop_anim_as[].
COOP_CLIPS = [
    ('CoopWait', 'Nml_Wait'), ('CoopWalk', 'Nml_Move_Walk'), ('CoopRun', 'Nml_Move_Run'),
    ('CoopDash', 'Nml_Move_Dash'), ('CoopJump', 'Nml_Wait_Jump'), ('CoopFall', 'Fall'),
    ('CoopGlide', 'Float_Float_F'), ('CoopSwimWait', 'Swim_Wait'), ('CoopSwim', 'Swim_Move_Slow_F'),
    ('CoopSwimFast', 'Swim_Move_Dash'), ('CoopClimbWait', 'Climb_Wall_Wait_FootL'), ('CoopClimb', 'Climb_Wall_Move_U'),
    ('CoopCut1', 'Sword_Attack_S1'), ('CoopCut2', 'Sword_Attack_S2'), ('CoopCut3', 'Sword_Attack_S3'),
    ('CoopCutFinish', 'Sword_Attack_SF'), ('CoopCutDash', 'Sword_Attack_Dash'), ('CoopCutSpin', 'Sword_Attack_Charge'),
    # (protocol 14) more states, and the two-handed sword / spear swings (runtime/coop.c avatar_as)
    ('CoopSquatWait', 'Squat_Wait_FootL'), ('CoopSquatMove', 'Squat_Move_Walk'), ('CoopGuard', 'Shield_Guard_Wait'),
    ('CoopBow', 'Bow_Attack_Charge'), ('CoopHorseWait', 'Horse_Wait'), ('CoopHorseRun', 'Horse_Move_Gear_2'),
    ('CoopClimbDown', 'Climb_Wall_Move_D'), ('CoopClimbLeft', 'Climb_Wall_Move_L'),
    ('CoopClimbRight', 'Climb_Wall_Move_R'),
    ('CoopLsword1', 'Lsword_Attack_S1'), ('CoopLswordFinish', 'Lsword_Attack_SF'),
    ('CoopSpear1', 'Spear_Attack_S1'), ('CoopSpearFinish', 'Spear_Attack_SF'),
    # (protocol 19) expanded actions: parry, dodges, landings, damage, bow release, death, charge attacks
    ('CoopGuardJust', 'Shield_Guard_Just'), ('CoopBackJump', 'A_Pose_Lsword_BackJump'),
    ('CoopSideHop', 'A_Pose_Lsword_Step'), ('CoopLand', 'A_Pose_Sword_Land'),
    ('CoopDamage', 'Nml_Damage_L_B'), ('CoopBowShoot', 'Bow_Attack_Shoot'),
    ('CoopDie', 'Nml_Die'), ('CoopLswordSpin', 'Lsword_Attack_Charge'),
    ('CoopSpearRush', 'Spear_Attack_Charge_Rush'),
    # (protocol 20) weapon throw aim & throw, object carry & throw
    ('CoopThrowAim', 'Sword_Throw_Charge_Wait'), ('CoopThrow', 'Sword_Throw_Throw'),
    ('CoopLswordThrowAim', 'Lsword_Throw_Charge_Wait'), ('CoopLswordThrow', 'Lsword_Throw_Throw'),
    ('CoopSpearThrowAim', 'Spear_Throw_Charge_Wait'), ('CoopSpearThrow', 'Spear_Throw_Throw'),
    ('CoopCarry', 'Lift_Up_Barrel'), ('CoopCarryThrow', 'Lift_Throw_Barrel'),
    # (protocol 23) movement family: shield surfing, ladders, slope slide, tumbling, wall jump, pushing, tired, brake
    ('CoopSurf', 'Shield_Board_Go2'), ('CoopSurfAir', 'Shield_Board_Fall_Loop'), ('CoopSurfJump', 'Shield_Board_Jump'),
    ('CoopSurfLand', 'Shield_Board_Land'), ('CoopSurfOn', 'Shield_Board_ON'), ('CoopSurfOff', 'Shield_Board_OFF'),
    ('CoopSurfStagger', 'Shield_Board_Stagger_Slope_0'),
    ('CoopLadderWait', 'Ladder_Wait_FootL'), ('CoopLadderUp', 'Ladder_Up_FootR'), ('CoopLadderDown', 'Ladder_Down'),
    ('CoopSlide', 'Slide_F_50'), ('CoopRolldown', 'Rolldown'), ('CoopClimbDash', 'Wall_Dash_FootL'),
    ('CoopPush', 'Push_Roll_Walk_ShoulderL'), ('CoopTired', 'Nml_Tired_Wait'), ('CoopBrake', 'Nml_Move_Run_Brake_FootL'),
    # (protocol 24) items and the Sheikah Slate (full body), then runes/items held while moving (upper body layer)
    ('CoopGet', 'Nml_Get'), ('CoopChestKick', 'Demo_Get_Kick_TreasureBox'), ('CoopChestOpen', 'Demo_Get_Unlock_Treasurebox'),
    ('CoopSlateSet', 'Demo_Common_SheikPad_Set_St'), ('CoopSlateLook', 'Demo_Common_SheikPad_LookPad'),
    ('CoopSlateTouch', 'Demo_Common_SheikPad_Touch'), ('CoopSlateDownload', 'Demo_Common_SheikPad_DownLoad_Ready_St'),
    ('CoopSlateWaist', 'Demo_Common_SheikPad_LookWaist'),
    ('CoopCookGood', 'Demo_Get_Cooking_Good_Loop'), ('CoopCookBad', 'Demo_Get_Cooking_Bad_Loop'),
    ('CoopLookAround', 'Nml_Lookaround'), ('CoopDive', 'Swim_Dive_St'),
    ('CoopRuneAim', 'Item_IceMaker_Ready'), ('CoopBombReady', 'Item_Bomb_Ready'), ('CoopMagne', 'MagneCatch_Wait'),
    ('CoopScope', 'Item_Scope_Ready'), ('CoopEquipOn', 'Equip_Sword_On_Natural'),
    ('CoopEquipOff', 'Equip_Sword_Off_Natural'), ('CoopWhistle', 'Horse_Call'),
    # (protocol 26) talking, doors, mounting, sand-seal surfing, warp, frozen, knocked down, swim/climb extras
    ('CoopTalk', 'Nml_Talk'), ('CoopTalking', 'Nml_Talk_Talk_L'), ('CoopTalkShow', 'Nml_Talk_Weapon_Show_Sword'),
    ('CoopTalkSlate', 'Nml_Talk_SheikPad_Show_On'), ('CoopHorseSoothe', 'Horse_Move_Soothe'),
    ('CoopHorseRodeo', 'Horse_Rodeo'), ('CoopWakeboard', 'WakeBoard_Normal'),
    ('CoopWakeboardAir', 'WakeBoard_Air'), ('CoopFreeze', 'Nml_Damage_Freeze'),
    ('CoopUnsteady', 'Nml_Wait_Unsteady'), ('CoopWaterfall', 'Swim_Waterfall_Up'),
    ('CoopClimbSlip', 'Climb_Slip_FootR'), ('CoopTalkHello', 'Nml_Talk_Hello'), ('CoopTalkYes', 'Nml_Talk_Yes'),
    ('CoopTalkSurprise', 'Nml_Talk_Surprise'), ('CoopTalkEmbarrass', 'Nml_Talk_Embarrass'),
    ('CoopTalkHandover', 'Nml_Talk_HoldOut'), ('CoopDoorPush', 'Door_Push_R'), ('CoopDoorSlide', 'Door_Slide_R'),
    ('CoopMount', 'Horse_Rideon_WaitHorse_Ed_R90'), ('CoopDismount', 'Horse_Dismount_R90'),
    ('CoopHorseJump', 'Horse_Jump_Gear_3'), ('CoopWarp', 'Demo_Warp_Nml'), ('CoopFreezeBreak', 'Freeze_Break'),
    ('CoopLandDamage', 'Nml_Damage_Land'), ('CoopStandup', 'Nml_Damage_L_F_Standup'),
    ('CoopGuardBreak', 'Shield_Guard_Break'), ('CoopGuardHit', 'Shield_Guard_Hit'), ('CoopSwimDie', 'Swim_Die'),
    ('CoopSwimJump', 'Swim_Jump_St'), ('CoopSwimAttack', 'Swim_Attack'),
    ('CoopClimbJump', 'Climb_Wall_Jump_U_FootR'), ('CoopClimbEdge', 'Climb_Wall_Ed_Edge_L'),
    ('CoopParaOn', 'Equip_Float_On'), ('CoopStagger', 'Nml_Stagger_U'),
    # (protocol 27) idles: random fidgets, hot / cold, lock-on stance (by weapon), hurt; and the upper-body AS of
    # standing with a weapon or bow in the hand (runtime/coop/avatar.inc armed_idle_as)
    ('CoopIdleSleepy', 'Random_Nml_Wait_Nemui'), ('CoopIdleRelax', 'Random_Nml_Wait_RelaxUpper'),
    ('CoopIdleFlex', 'Random_Nml_Wait_Kinnikujiman'), ('CoopIdleWipe', 'Random_Squat_Wait_WipeHand_FootL'),
    ('CoopColdFidget', 'Nml_Cold_Wait_Random'), ('CoopHotFidget', 'Nml_Hot_Wait_Random'),
    ('CoopColdWait', 'Nml_Cold_Wait'), ('CoopHotWait', 'Nml_Hot_Wait'),
    ('CoopLockonWait', 'Nml_LockonBattle_Wait'), ('CoopHurtWait', 'Nml_Damage_Wait'),
    ('CoopLockonSword', 'Sword_Lockon_Wait'), ('CoopLockonLsword', 'Lsword_Lockon_Wait'),
    ('CoopLockonSpear', 'Spear_Lockon_Wait'),
    ('CoopArmSword', 'A_Pose_Sword_Wait'), ('CoopArmLsword', 'A_Pose_Lsword_Wait'),
    ('CoopArmSpear', 'A_Pose_Spear_Wait'), ('CoopArmBow', 'A_Pose_Bow_Wait'),
    # (protocol 28) jump / horse attacks, horse extras, putting down, climb extras, selfie, turns; weapon variants
    ('CoopCutJumpLoop', 'Sword_Attack_Jump_Loop'), ('CoopCutFall', 'Sword_Attack_Fall'),
    ('CoopCutHorseCharge', 'Sword_Charge_Horse_Wait'), ('CoopSelfie', 'SelfCameraPose_RaiseHandL'),
    ('CoopDemoLookaround', 'Nml_Lookaround'), ('CoopCutJumpSt', 'Sword_Attack_Jump_F_St'),
    ('CoopCutJumpLand', 'Sword_Attack_Jump_F_Ed'), ('CoopCutFallLand', 'Sword_Attack_Fall_Ed'),
    ('CoopCutHorse', 'Sword_Attack_Horse_R'), ('CoopHorseCrash', 'Horse_Crash'),
    ('CoopHorseSlip', 'Horse_Move_Slip'), ('CoopHorseCourbette', 'Horse_Courbette_Gear_3'),
    ('CoopHorseDead', 'Nml_Die_Horse_R'), ('CoopHorseSpur', 'Horse_Move_Gear_3_Go'),
    ('CoopGrabPut', 'Lift_Put_Rock'), ('CoopParaOff', 'Equip_Float_Off'),
    ('CoopLiftPutPouch', 'Demo_Lift_Put_Pouch_L'), ('CoopClimbTreeTop', 'Climb_Tree_Top_Sharp_FootL'),
    ('CoopClimbTreeEd', 'Climb_Tree_Ed_Sharp'), ('CoopClimbTreeTurn', 'Climb_Tree_Turn_Sharp_R0_FootLtoR'),
    ('CoopGroundDownWall', 'Climb_Wall_DownToWall'), ('CoopLadderJump', 'Ladder_Jump_FootL'),
    ('CoopLadderToClimb', 'Climb_Wall_Jump_L_FootL'), ('CoopWallOff', 'Climb_Wall_Off_Tired_FootL'),
    ('CoopWallOffSquat', 'Climb_WallOff_ToSquat_FootL'), ('CoopMasterDead', 'MasterSwordDead'),
    ('CoopTurn', 'Nml_Move_Run_Brake_FootL'), ('CoopTurnLockon', 'Nml_Lockon_Turn_R'),
    ('CoopDemoTurn', 'Demo_Turn_Wait90R'), ('CoopEquipNg', 'Equip_Empty_On_Natural'),
    ('CoopBowReload', 'Bow_Attack_Load'), ('CoopThrowCatch', 'Sword_Throw_Catch'),
    ('CoopItemLOn', 'Equip_Item_L_On'), ('CoopItemLOff', 'Equip_Item_L_Off'),
    ('CoopCutJumpLoopLsword', 'Lsword_Attack_Jump_Loop'), ('CoopCutJumpLoopSpear', 'Spear_Attack_Jump_D30'),
    ('CoopCutFallLsword', 'Lsword_Attack_Jump_Loop'), ('CoopCutFallSpear', 'Spear_Attack_Fall'),
    ('CoopCutHorseChargeLsword', 'Lsword_Charge_Horse_Wait'),
    ('CoopCutHorseChargeSpear', 'Spear_Charge_Horse_Wait'), ('CoopSelfieLsword', 'SelfCameraPose_Lsword'),
    ('CoopSelfieSpear', 'SelfCameraPose_Spear'), ('CoopCutJumpStLsword', 'Lsword_Attack_Jump'),
    ('CoopCutJumpStSpear', 'Spear_Attack_Jump_D60'), ('CoopCutJumpLandLsword', 'Lsword_Attack_Jump_Land'),
    ('CoopCutJumpLandSpear', 'Spear_Attack_Jump_F_Ed'), ('CoopCutFallLandLsword', 'Lsword_Attack_Jump_Land'),
    ('CoopCutFallLandSpear', 'Spear_Attack_Fall_Ed'), ('CoopCutHorseLsword', 'Lsword_Attack_Horse_R'),
    ('CoopCutHorseSpear', 'Spear_Attack_Horse_R30'), ('CoopLswordThrowCatch', 'Lsword_Throw_Catch'),
    # (protocol 81, runtime/coop/eat.inc) eating / drinking from the inventory: the pause-menu Link's UseItem cases
    # (PauseMenuPlayer_UseItem.bas: EatFood, EatCookingDish, EatCookingSkewer, EatBizarre, EatTooHard, Drink, UseFairy)
    ('CoopEatFood', 'Eat_OneHand_R'), ('CoopEatDish', 'Eat_Normal'), ('CoopEatSkewer', 'Eat_BBQ'),
    ('CoopEatBizarre', 'Eat_LookBad'), ('CoopEatHard', 'Eat_Hard'), ('CoopEatDrink', 'Eat_Drink'),
    ('CoopEatFairy', 'Eat_Fairy'),
]
# (protocol 81) The face of each eat case: the branch of PauseMenuPlayer_FaceUseItem.bas for that case (its root is a
# UseItemSelector; child i = case i), copied to the root of its own AS (face clip + face texture animation).
EAT_FACES = ['CoopXFaceEatFood', 'CoopXFaceEatDish', 'CoopXFaceEatSkewer', 'CoopXFaceEatBizarre', 'CoopXFaceEatHard',
             'CoopXFaceEatDrink', 'CoopXFaceEatFairy']


def eat_face_files():
    """{AS name: .bas bytes} for EAT_FACES, from the player's PauseMenuPlayer pack ({} when it is missing)."""
    path = game_file('Actor', 'Pack', 'PauseMenuPlayer.sbactorpack')
    if not os.path.exists(path):
        return {}
    pk = oead.Sarc(oead.yaz0.decompress(open(path, 'rb').read()))
    raw = bytes(pk.get_file('Actor/AS/PauseMenuPlayer_FaceUseItem.bas').data)
    out = {}
    for i, name in enumerate(EAT_FACES):
        pio = oead.aamp.ParameterIO.from_binary(raw)
        els = pio.lists['Elements'].lists
        root = els['Element0']
        if int(root.objects['Parameters'].params['TypeIndex'].v) != 87:  # (UseItemSelector)
            return {}
        k = int(root.objects['Children'].params[f'Child{i}'].v)
        els['Element0'] = oead.aamp.ParameterIO.from_binary(raw).lists['Elements'].lists[f'Element{k}']
        out[name] = pio.to_binary()
    return out


def noshield_draw_files(src, files=None):
    """(NOSHIELD, 2026-12-10, #105) {AS name: .bas bytes}: the player's draw / sheathe for an upper body without a shield.
    The one-handed sword clips also move the left arm to the back for the shield; on a Link without one the game keeps
    that arm in his idle (measured, probe_arm). Here every standing sword clip becomes a BoneBlender as the game's own
    (Player_DemoWait): the sword clip, and the idle on the mask ArmL. files: the figure's own copies (figure_as_files)."""
    def tree(fn):
        return oead.aamp.ParameterIO.from_binary(files[fn][1]) if files and fn in files else aamp(src, f'Actor/AS/{fn}.bas')
    def clip(e):
        prm = e.objects['Parameters'].params
        return str(prm['FileName'].v) if 'FileName' in prm else ''
    def arm_l_blend():
        for _, e in aamp(src, 'Actor/AS/Player_DemoWait.bas').lists['Elements'].lists.items():
            if int(e.objects['Parameters'].params['TypeIndex'].v) != 5 or 'Extend' not in e.lists:
                continue
            for _, l in e.lists['Extend'].lists.items():
                for _, o in l.objects.items():
                    if any(isinstance(v.v, oead.FixedSafeString32) and str(v.v) == 'ArmL' for _, v in o.params.items()):
                        return e
        return None
    out = {}
    for name, fn, want in (('CoopEquipOnNS', 'Player_WeaponEquipOn', 'Equip_Sword_On_Natural'),
                           ('CoopEquipOffNS', 'Player_WeaponEquipOff', 'Equip_Sword_Off_Natural')):
        try:
            pio = tree(fn)
        except (AttributeError, RuntimeError):  # (a mod's partial pack)
            return {}
        els = pio.lists['Elements'].lists
        keys = [str(k.hash) for k, _ in els.items()]
        again = tree(fn)
        leaves = {str(k.hash): e for k, e in again.lists['Elements'].lists.items()}
        n = len(keys)
        # (STANCENS, 2026-12-15, a play test showed the no-shield sheathe in the fighting stance looked off;
        # probe_redraw NOSH=1 STANCE=zl: wrist mean 27-39 cm) the lock-on stance plays the *_Lockon sword clips, which
        # this left untouched (still reaching for a shield); there the arm is held in the game's own no-shield stance
        # pose SwordNoShield_Lockon_Wait (Player_WaitAttentionUpper) instead of the standing idle.
        lockon = want.replace('_Natural', '_Lockon')
        for k in keys:
            if clip(leaves[k]) not in (want, lockon):
                continue
            arm_clip = 'Nml_Wait' if clip(leaves[k]) == want else 'SwordNoShield_Lockon_Wait'
            try:
                blend = arm_l_blend()
            except (AttributeError, RuntimeError):
                blend = None
            if blend is None or src.get_file('Actor/AS/Player_SquatBowWait.bas') is None:
                return {}
            idle = aamp(src, 'Actor/AS/Player_SquatBowWait.bas').lists['Elements'].lists['Element0']
            setp(idle.objects['Parameters'], 'FileName', arm_clip)
            setp(blend.objects['Children'], 'Child0', n)
            setp(blend.objects['Children'], 'Child1', n + 1)
            # (2026-12-15, #122 FairoxSama "without a shield the animations break": the draw snap starts the tree with no
            # fade, but clips inside a blend still fade in by their own Morph (6 frames): the hand lagged ~0.2 s behind the
            # player's, which snaps. The game's own draw snaps; so do these.)
            for leaf in (leaves[k], idle):
                if 'Morph' in leaf.objects['Parameters'].params:
                    setp(leaf.objects['Parameters'], 'Morph', 0.0)
            els[f'Element{n}'] = leaves[k]  # (from a second copy: adding to els moves its own entries)
            els[f'Element{n + 1}'] = idle
            els[oead.aamp.Name(int(k))] = blend
            n += 2
        if n == len(keys):
            return {}  # (a mod's draw without the game's clips: the runtime keeps the plain one)
        out[name] = pio.to_binary()
    return out


def setp(obj, key, value):
    """Set a parameter keeping its type (string ref, fixed-size string, bool...)."""
    old = obj.params[key].v
    if isinstance(old, (oead.FixedSafeString32, oead.FixedSafeString64, oead.FixedSafeString256)):
        value = type(old)(value)
    elif isinstance(old, oead.U32):
        value = oead.U32(value)
    elif type(old) is int:  # (a plain Python int would become an F32)
        value = oead.S32(value)
    obj.params[key] = oead.aamp.Parameter(value)


def aamp(sarc, path):
    return oead.aamp.ParameterIO.from_binary(bytes(sarc.get_file(path).data))


def look_base(name):
    """(mod looks) Dm_CoopLinkS_M -> Dm_CoopLinkS, Dm_CoopM_<armor> -> Dm_CoopA_<armor>; look 2+: _M2 / CoopM2_."""
    m = re.match(r'^Dm_CoopM[A-Za-z0-9]*_(.*)$', name)
    if m:
        return 'Dm_CoopA_' + m.group(1)
    m = re.match(r'^Dm_CoopLnk([A-Z])[A-Z]$', name)
    if m:
        return 'Dm_CoopLink' + m.group(1)
    m = re.match(r'^(Dm_CoopLink.+?)_M[A-Za-z0-9]*$', name)
    return m.group(1) if m else name


def make_pack(stole, player, name, link_model, player_as, profile=None, model_user='CoopLink', bow_as=None,
              is_mod_look=False, look=1):
    """An actor pack from the Dm_PlayerStole2 one (same SARC settings), with its own name.
    player_as: True = the player's AS list + the Coop* AS ('CoopLink'); 'coop' = only the Coop* AS ('CoopArmor', for
    the armor puppets that play the avatar's AS in step with it)."""
    w = oead.SarcWriter.from_sarc(stole)
    w.files.clear()
    link = aamp(stole, 'Actor/ActorLink/Dm_PlayerStole2.bxml')
    t = link.objects['LinkTarget']
    setp(t, 'GParamUser', name)
    if profile:
        setp(t, 'ProfileUser', profile)
    gparam = aamp(stole, 'Actor/GeneralParamList/Dm_PlayerStole2.bgparamlist')
    w.files['Actor/AIProgram/DemoDummy.baiprog'] = bytes(stole.get_file('Actor/AIProgram/DemoDummy.baiprog').data)
    if link_model:  # 'player': the player's model list; (folder, unit): the puppet's list with that model in it
        setp(t, 'ModelUser', model_user)  # (own name per actor: resources are cached by path)
        # (2026-11-14) Dm_CoopLinkF: the avatar with the player's own effect set (swim ripples, splashes, dust...;
        # runtime/coop/avatarfx.inc writes the other player's effect properties into it)
        setp(t, 'ElinkUser', 'Player_GameRom' if look_base(name) in (AVATAR_FX_ACTOR, AVATAR_SND_ACTOR) else 'Dummy')
        # (2026-11-14) Dm_CoopLinkS: also the player's own sound set (SLink user GameROMPlayer): the voice / action
        # sounds the player's AS start play on the avatar (runtime/coop/avatarsnd.inc)
        if look_base(name) == AVATAR_SND_ACTOR:
            setp(t, 'SlinkUser', 'GameROMPlayer')
        # (2026-11-14) weapon puppets keep their real weapon's sound set (sword swing sounds, avatarsnd.inc)
        if name in PUPPET_SLINK:
            setp(t, 'SlinkUser', PUPPET_SLINK[name])
        # (2026-11-16) melee weapon puppets keep their real weapon's effect set too (ElinkUser WeaponSpear /
        # WeaponLsword / Weapon_Sword_001...: SpearAttack, Blur_Default trails; runtime/coop/avatarfx.inc fires them)
        if name in PUPPET_ELINK:
            setp(t, 'ElinkUser', PUPPET_ELINK[name])
        setp(gparam.objects['Event'], 'VisibleOffActor1', '')
        if isinstance(link_model, (tuple, list)):  # one (folder, unit), or a list of them (one ModelData each)
            parts = [link_model] if isinstance(link_model, tuple) else link_model
            models = aamp(stole, 'Actor/ModelList/PlayerStole2.bmodellist')
            for i, (folder, unit) in enumerate(parts):
                md = aamp(stole, 'Actor/ModelList/PlayerStole2.bmodellist').lists['ModelData'].lists['ModelData_0']
                setp(md.objects['Base'], 'Folder', folder)
                setp(md.lists['Unit'].objects['Unit_0'], 'UnitName', unit)
                models.lists['ModelData'].lists[f'ModelData_{i}'] = md
            if player_as:
                # Multi-slot skeletal blending: copy slot definitions from Player_Link.bmodellist (slots 0..4)
                pmodels = aamp(player, 'Actor/ModelList/Player_Link.bmodellist')
                models.lists[oead.aamp.Name(4041283375)] = pmodels.lists[oead.aamp.Name(4041283375)]
        else:
            models = aamp(player, 'Actor/ModelList/Player_Link.bmodellist')
            setp(models.objects['Attention'], 'IsEnableAttention', False)
        w.files[f'Actor/ModelList/{model_user}.bmodellist'] = models.to_binary()
        if look_base(name) in (AVATAR_FX_ACTOR, AVATAR_SND_ACTOR):
            # The SwordBlur callback reads the wielder's per-animation trail samples.
            anim_info_user = look_list_name('CoopLink', look) if is_mod_look else 'CoopLink'
            setp(t, 'AnimationInfo', anim_info_user)
            w.files[f'Actor/AnimationInfo/{anim_info_user}.baniminfo'] = bytes(
                player.get_file('Actor/AnimationInfo/GameROMPlayer.baniminfo').data)
    elif name in GLIDER_VARIANTS:  # (hairglider) a glider puppet with a renamed paraglider copy, its own list name
        folder, list_name = GLIDER_VARIANTS[name]
        models = aamp(stole, 'Actor/ModelList/PlayerStole2.bmodellist')
        md = models.lists['ModelData'].lists['ModelData_0']
        setp(md.objects['Base'], 'Folder', folder)
        setp(md.lists['Unit'].objects['Unit_0'], 'UnitName', folder)
        setp(t, 'ModelUser', list_name)
        w.files[f'Actor/ModelList/{list_name}.bmodellist'] = models.to_binary()
    else:
        w.files['Actor/ModelList/PlayerStole2.bmodellist'] = bytes(stole.get_file('Actor/ModelList/PlayerStole2.bmodellist').data)
    if player_as:
        # (its own name: the game caches resources by path, so a "Player" list would be the player's already-loaded one)
        slim = player_as == 'coop'
        as_user = (look_list_name('CoopArmor', look) if is_mod_look else 'CoopArmor') if slim else (
            look_list_name('CoopLink', look) if is_mod_look else 'CoopLink')
        setp(t, 'ASUser', as_user)
        aslist = aamp(player, 'Actor/ASList/Player.baslist')
        if (is_mod_look or MOD_PLAYER_ANIM is not None) and 'AddReses' in aslist.lists:
            # (2026-12-01) Every mod look's figures use their OWN animation resource; a look that does not change the
            # animation gets a copy of the game's under its own name (PlayerMAnimation / Player<tag>Animation). A
            # renamed copy used to make the game delete the figure, but that was the broken model copy, not this.
            # The vanilla figure of a Link partner uses PlayerVAnimation when a look changes the animation (emitted).
            anim_res = ('PlayerMAnimation' if look <= 1 else f'Player{look_tag(look)}Animation') \
                if is_mod_look else 'PlayerVAnimation'
            for _, o in aslist.lists['AddReses'].objects.items():
                if 'Anim' in o.params and str(o.params['Anim'].v) == 'Player_Animation':
                    setp(o, 'Anim', anim_res)
            if is_mod_look and ANIM_SETS:  # (za2) the look's own extra sets (served at Model/<set>.sbfres for all)
                mod_list = aamp(ANIM_SETS['gp_sarc'], 'Actor/ASList/Player.baslist')
                reses = aslist.lists['AddReses'].objects
                n = len(reses)
                for _, o in mod_list.lists['AddReses'].objects.items():
                    if 'Anim' in o.params and str(o.params['Anim'].v) in ANIM_SETS['names']:
                        reses[f'AddRes_{n}'] = o
                        n += 1
        # (protocol 29, tree mode) the armor puppets play the player's own AS too, in step with the avatar: their list
        # holds the player's defines as well, but not the files: Actor/AS/Player_*.bas are the player's own paths,
        # loaded with the player (resources are cached by path) and in the avatar's pack.
        if not slim:
            for f in player.get_files():
                if f.name.startswith('Actor/AS/'):
                    # (2026-12-01, per-look voices) the SLink key a Voice AS fires (Player_VoiceJump -> PV405): the
                    # runtime plays the partner look's own bank for it (coop_voice_keys.txt)
                    fn = f.name.rsplit('/', 1)[-1]
                    # (2026-12-04) the Face* AS too (FaceCut: PV000_00..PV004_03 swing grunts, FaceDamageS/M/L: hurt):
                    # every key an AS can fire, in file order; the figure's renamed CoopX AS fire none themselves
                    if fn.startswith(('Player_Voice', 'Player_Face')) and fn.endswith('.bas'):
                        keys = list(dict.fromkeys(k.decode() for k in re.findall(rb'PV\d{3}(?:_\d\d)?', bytes(f.data))))
                        if keys:
                            VOICE_KEYS[fn[len('Player_'):-len('.bas')]] = keys
                    if fn.startswith('Player_Voice') and fn.endswith('.bas'):
                        if is_mod_look and LOOK_BANK:
                            continue  # (the look has its own bank: coop/voices.inc plays it; the game's stays out)
                    w.files[f.name] = bytes(f.data)
        # The player's own AS are decision trees fed by the player code (speed, angles...); the avatar plays these
        # single-clip ones instead (runtime/coop.c COOP_ANIM_* -> Coop<Name>), one clip of Player_Animation each.
        template = aamp(player, 'Actor/AS/Player_SquatBowWait.bas')  # (one TypeIndex 67 element: FileName, Morph)
        # The game looks AS names up in the list by binary search: the defines stay sorted by name.
        defines = aslist.lists['ASDefines'].objects
        # (protocol 29) The player's Face* / Voice* AS (face slot 3) are renamed CoopX<name> on the avatar and its
        # puppets: the player's AS start them with AS events by name (Nml_Wait -> "FaceDefault"), which on this NPC
        # class land in the upper-body slot 1 (seen 2026-11-10) and freeze the arms. Renamed, the events find nothing;
        # runtime/coop.c plays them as CoopX<name> in slot 3 itself.
        rows = [(('CoopX' + n) if n.startswith(('Face', 'Voice')) else n, f) for n, f in
                ((str(o.params['Name'].v), str(o.params['Filename'].v)) for _, o in defines.items())
                if not (is_mod_look and LOOK_BANK and n.startswith('Voice'))]
        # (idlehair) the figure's own copies of the AS files a look changes, and its Wait without random fidgets
        as_src, as_tag, own_as = figure_as_files(player, is_mod_look, look)
        if own_as:
            rows = [(n, own_as[f][0] if f in own_as else f) for n, f in rows]
            for nm, data in own_as.values():
                w.files[f'Actor/AS/{nm}.bas'] = data
        for as_name, clip in COOP_CLIPS:
            el = template.lists['Elements'].lists['Element0'].objects['Parameters']
            el.params['FileName'] = oead.aamp.Parameter(oead.FixedSafeString64(clip))
            w.files[f'Actor/AS/Player_{as_name}.bas'] = template.to_binary()
            rows.append((as_name, f'Player_{as_name}'))
        for as_name, data in eat_face_files().items():  # (protocol 81) eat faces (files in the avatar's pack)
            if not slim:
                w.files[f'Actor/AS/Player_{as_name}.bas'] = data
            rows.append((as_name, f'Player_{as_name}'))
        for as_name, data in noshield_draw_files(as_src, own_as).items():  # (NOSHIELD, astree.inc)
            fn = (f'Coop{as_tag}_' if own_as else 'Player_') + as_name
            if not slim:
                w.files[f'Actor/AS/{fn}.bas'] = data
            rows.append((as_name, fn))
        if slim and ARM_WAIT:
            # (2026-11-18, guard-down: "the head comes off") Player_Wait.bas plays the transition
            # Nml_LockonBattleToWait after WaitAttention / CutS1 only when a bone test (Skl_Root,Z / Toe_R,Z) says so.
            # The head / upper armor puppets have no Toe_R and always took it, while the avatar's body stood up with
            # the plain idle (and in a later run the other way round). The puppets' "Wait" is a copy whose bone test
            # never picks the transition, "CoopArmWaitT" one that always does: runtime/coop/astree.inc (clip match)
            # plays CoopArmWaitT on a puppet when the avatar's body took the transition.
            # --no-arm-wait: the player's own Player_Wait.bas.
            for as_name, keep in (('Wait', 'Child1'), ('CoopArmWaitT', 'Child0')):
                # (idlehair) from the figure's own Wait (its look's, without random fidgets), under its look's name
                wait = oead.aamp.ParameterIO.from_binary(own_as['Player_Wait'][1]) if 'Player_Wait' in own_as \
                    else aamp(as_src, 'Actor/AS/Player_Wait.bas')
                els = [e for _, e in wait.lists['Elements'].lists.items()]
                fixed = 0
                for e in els:
                    ch = e.objects.get('Children') if 'Children' in e.objects else None
                    if int(e.objects['Parameters'].params['TypeIndex'].v) != 44 or ch is None or len(ch.params) != 2:
                        continue
                    c0 = int(ch.params['Child0'].v)
                    if 'LockonBattleToWait' in str(els[c0].objects['Parameters'].params.get('FileName', oead.aamp.Parameter('')).v):
                        both = ch.params[keep]  # (a copy keeps the Int type; Parameter(int) is F32)
                        ch.params['Child0'] = ch.params['Child1'] = both
                        fixed += 1
                if not fixed:
                    continue
                fn = (f'Coop{as_tag}_' if own_as else '') + 'Player_CoopArmWait' + ('T' if as_name != 'Wait' else '')
                w.files[f'Actor/AS/{fn}.bas'] = wait.to_binary()
                if as_name == 'Wait':
                    rows = [(n, fn if n == 'Wait' else f) for n, f in rows]
                else:
                    rows.append((as_name, fn))
        rows.sort(key=lambda r: r[0].encode())
        defines.clear()
        for i, (nm, fn) in enumerate(rows):
            d = oead.aamp.ParameterObject()
            d.params['Name'] = oead.aamp.Parameter(oead.FixedSafeString64(nm))
            d.params['Filename'] = oead.aamp.Parameter(oead.FixedSafeString64(fn))
            defines[f'ASDefine_{i}'] = d
        w.files[f'Actor/ASList/{as_user}.baslist'] = aslist.to_binary()
    elif bow_as is not None:
        # The real bow's limbs and string have their own draw and release clips.
        # Keep the puppet's dummy AI and use an independent animation list.
        bow, source = bow_as
        own_as = 'CoopW_' + source
        setp(t, 'ASUser', own_as)
        aslist = bow.get_file(f'Actor/ASList/{source}.baslist')
        w.files[f'Actor/ASList/{own_as}.baslist'] = bytes(aslist.data)
        for resource in bow.get_files():
            if resource.name.startswith('Actor/AS/'):
                w.files[resource.name] = bytes(resource.data)
    else:
        w.files['Actor/ASList/DemoDummy.baslist'] = bytes(stole.get_file('Actor/ASList/DemoDummy.baslist').data)
    # (2026-11-14) NOT the player's bone control (BoneControlUser = a copy of Player_Link.bbonectrl) on the avatar:
    # tried for the bow aim, both games crashed (access at 0x188) right after the avatar spawned, also with the aim
    # code off. runtime/coop/aim.inc adds its own bone modifier instead.
    if name in (BODY_ACTOR, HORSE_BODY_ACTOR) and AVATAR_PHYSICS:
        # (2026-11-11: collision with the other player) A body for the avatar, so the local
        # player bumps into the other player: one Keyframed capsule (r 0.4, y 0..1.9) copied from the mannequins'
        # Mannequin.bphysics. Its own name (resources are cached by path). runtime/coop/objects.inc collide_frame moves
        # it with the avatar (or parks it out of the way: stale data, teleports, climbing...).
        # Its own actor WITHOUT a model (2026-11-11 afternoon): on the avatar itself the model follows the body, so
        # the avatar's body, head and gear faced +z (the body had no rotation) and sat 60 m down while the body was
        # parked, away from its armor puppets (otherwise the other Link's head and body parts drift apart).
        # (2026-11-14: collision between the horses) Dm_CoopHorseBody: the same, with a horse-
        # sized capsule lying along the horse (horse_body_physics); runtime/coop/horse.inc horse_body_frame.
        phys = 'CoopHorseBody' if name == HORSE_BODY_ACTOR else 'CoopLinkE'
        setp(t, 'PhysicsUser', phys)
        setp(t, 'ModelUser', 'Dummy')
        setp(t, 'ElinkUser', 'Dummy')
        setp(t, 'ASUser', 'Dummy')
        for f in ('Actor/ModelList/PlayerStole2.bmodellist', 'Actor/ASList/DemoDummy.baslist'):
            if f in w.files:
                del w.files[f]
        w.files[f'Actor/Physics/{phys}.bphysics'] = HORSE_BODY_PHYSICS if name == HORSE_BODY_ACTOR else AVATAR_PHYSICS
    if name == STEP_ACTOR:
        # (2026-11-14) The avatar's footsteps: only the player's footstep sound set (SLink user PlayerFootStep), no
        # model, no effects. runtime/coop/avatarsnd.inc puts it at the avatar's foot and fires "PlayerFootStep".
        setp(t, 'ElinkUser', 'Dummy')
        setp(t, 'SlinkUser', 'PlayerFootStep')
    if name in SOUND_HELPERS:
        # (2026-12-13, PARTNERSND3, GitHub #112) Model-less sound helpers: only another actor's sound set, fired by
        # runtime/coop/avatarsnd.inc (eating: the pause-menu Link's set) and coop/pvp.inc + magbeam (the partner's remote
        # bombs: the bomb's set, whose always-on triggers play its appear sound and hum while the helper exists;
        # Magnesis: the Slate's Magnesis glove set).
        setp(t, 'ElinkUser', 'Dummy')
        setp(t, 'SlinkUser', SOUND_HELPERS[name])
    if name == BOLTFX_ACTOR:
        # (2026-12-08, #31-a) The lightning's warning sparks (key Chemical_LightningSign_OT, effect LightningSign_OT)
        # are played by the game's element objects through the effect set "Chemical"; the partner's gear puppets have
        # no element object, so this model-less actor carries that set to the avatar's back while the other game warns.
        setp(t, 'ElinkUser', 'Chemical')
    if name in (GLIDEFX_ACTOR, STEP_ACTOR, BOLTFX_ACTOR) or name in SOUND_HELPERS:
        # (2026-11-11: the little wind effect was missing while the other player glides) Only the paraglider's
        # effect set (ElinkUser / ActorInfo elink PlayerStole2, kept from Dm_PlayerStole2), no model: the game has
        # model-less effect actors too (EfLocater_*). runtime/coop/avatar.inc glidefx_frame creates it only while the
        # other player glides (on the avatar it also trailed a walking avatar).
        setp(t, 'ModelUser', 'Dummy')
        setp(t, 'ASUser', 'Dummy')
        for f in ('Actor/ModelList/PlayerStole2.bmodellist', 'Actor/ASList/DemoDummy.baslist'):
            if f in w.files:
                del w.files[f]
    if look_base(name) == HAIR_ACTOR and HAIR_CLOTH:
        # (2026-11-18) Link's hair strands are Havok cloth (Armor_Default_Head.bphysics: cloth only, 11 strands on
        # Hair_Root): the hair puppet gets the same cloth so the fringe and pony tail sway instead of hanging stiff.
        # (2026-11-30, issue #16) Both vanilla (Dm_CoopA_) and mod-look (Dm_CoopM_) hair puppets get their own
        # PhysicsUser and cloth_setup_file_path so vanilla Link and modded Linkle/Zelda hair cloth never collide.
        # (2026-12-04, issue #30) Mod looks whose pack overrides Armor_Default_Head cloth (Zelda's Ballad:
        # Npc_Zelda_Miko.bphysics/.hkcl for Hair_1_C..Hair_5_C) use their own cloth merged over the game's pack.
        real = HAIR_ACTOR[len('Dm_CoopA_'):]
        if is_mod_look and LOOK_HAIR_CLOTH:
            rp, custom = look_hair_pack(real)
            if custom:
                pu = str(aamp(rp, f'Actor/ActorLink/{real}.bxml').objects['LinkTarget'].params['PhysicsUser'].v)
                print(f'look hair cloth: {name} uses {pu} from the look')
        else:
            rp_path = os.path.join(GAME, 'Actor', 'Pack', f'{real}.sbactorpack')
            rp = oead.Sarc(oead.yaz0.decompress(open(rp_path, 'rb').read()))
        own_phys = (('CoopM_Default_Head' if look <= 1 else f'Coop{look}_Default_Head')
                    if is_mod_look else 'CoopV_Default_Head')
        cloth_dir = (('CoopM_Default' if look <= 1 else f'Coop{look}_Default')
                     if is_mod_look else 'CoopV_Default')
        cloth_physics(w, t, rp, aamp(rp, f'Actor/ActorLink/{real}.bxml').objects['LinkTarget'], real,
                      own=own_phys, cloth_dir=cloth_dir, keep_support=HAIR_SUPPORT_BONE)
    elif (ARMOR_CLOTH and look_base(name).startswith('Dm_CoopA_Armor_') and
          look_base(name) not in (HAIR_ACTOR, LOWER_DEFAULT_ACTOR, UPPER_DEFAULT_ACTOR)):
        # (2026-12-02 figures2, user report: Link's cap never moved on partner screens; a Discord player: the Cap of the
        # Sky sticks straight up and back) Long caps, hoods, scarves and capes are Havok cloth on the real armor
        # (Armor_210_Head: Cap of Twilight, Armor_215: Sky, Armor_230: Hero...); the puppet had PhysicsUser Dummy, so
        # the cloth bones stayed in their rest pose. Like the hair: a cloth-only copy of the GAME's armor physics
        # under its own name (CoopC_<physics>: the real armor's own .bphysics path is the local player's when worn).
        # The game's hkcl keeps its path (same data). Build off switch: SAVAGEWIND_COOP_ARMORCLOTH=0 or
        # --no-armor-cloth.
        real = look_base(name)[len('Dm_CoopA_'):]
        rp_path = os.path.join(GAME, 'Actor', 'Pack', f'{real}.sbactorpack')
        if os.path.isfile(rp_path):
            rp = oead.Sarc(oead.yaz0.decompress(open(rp_path, 'rb').read()))
            rl = rp.get_file(f'Actor/ActorLink/{real}.bxml')
            if rl is not None:
                rlt = oead.aamp.ParameterIO.from_binary(bytes(rl.data)).objects['LinkTarget']
                cloth_physics(w, t, rp, rlt, real, own=f'CoopC_{rlt.params["PhysicsUser"].v}')
    w.files[f'Actor/ActorLink/{name}.bxml'] = link.to_binary()
    w.files[f'Actor/GeneralParamList/{name}.bgparamlist'] = gparam.to_binary()
    _, data = w.write()
    os.makedirs(os.path.join(OUT, 'Actor', 'Pack'), exist_ok=True)
    with open_new(os.path.join(OUT, 'Actor', 'Pack', f'{name}.sbactorpack')) as f:
        f.write(oead.yaz0.compress(data))
    return len(data)


BOOM_ACTOR = 'Dm_CoopBoom'


def make_boom():
    """(protocol 33, runtime/coop/pvp.inc pvp_boom) The other player's remote bomb blowing up, seen in our game: a copy
    of BarrelBomb whose AI goes straight to its explosion (Root -> 爆発: BombExplode + a 16-frame timer, then Delete)
    and whose physics has no attack sensor (AtkExplode removed: it hurts nothing here, the runtime applies the blast's
    damage itself) and a body that touches nothing (EntityNoHit, keyframed). Effects / sounds stay BarrelBomb's."""
    src = oead.Sarc(oead.yaz0.decompress(open(game_file('Actor', 'Pack', 'BarrelBomb.sbactorpack'), 'rb').read()))
    w = oead.SarcWriter.from_sarc(src)
    link = aamp(src, 'Actor/ActorLink/BarrelBomb.bxml')
    t = link.objects['LinkTarget']
    setp(t, 'AIProgramUser', 'CoopBoom')  # (own names for the changed files: resources are cached by path)
    setp(t, 'PhysicsUser', 'CoopBoom')
    chem = None
    if os.environ.get('SAVAGEWIND_COOP_BOOMLOOK') != '0':
        # (2026-12-16, GitHub #3 comment by ForciHunter: "the bomb from the other player uses the barrel explosion
        # instead of the blue bomb explosion", it set grass on fire and looked bigger) The blast now takes the rune
        # bomb's effect set (ElinkUser Bomb), sound set (SlinkUser RemoteBomb) and chemistry (res_type bomb_ancient,
        # attribute 1033, as RemoteBomb.bchemical: the barrel's "BarrelBomb" type is a fire blast that lights grass).
        # Build off switch: SAVAGEWIND_COOP_BOOMLOOK=0 (the barrel's blast as before).
        setp(t, 'ElinkUser', 'Bomb')
        setp(t, 'SlinkUser', 'RemoteBomb')
        setp(t, 'ChemicalUser', 'CoopBoom')
        chem = aamp(src, 'Actor/Chemical/BarrelBomb.bchemical')
        body = chem.lists['chemical_root'].lists['chemical_body'].objects
        setp(body['shape_00'], 'res_type_id', 'bomb_ancient')
        body['rigid_c_00'].params['attribute'] = oead.aamp.Parameter(oead.U32(1033))
        body['rigid_c_00'].params['burn_out_time'] = oead.aamp.Parameter(oead.F32(10.0))
    ai = aamp(src, 'Actor/AIProgram/BarrelBomb.baiprog')
    if os.environ.get('COOP_BOOM_DIRECT') == '1':  # (tried first, 2026-11-11: no blast, the barrel just stood there)
        root = ai.lists['AI'].lists['AI_0']
        assert str(root.objects['Def'].params['Name'].v) == 'Root'
        idx = root.objects['ChildIdx']
        key = [k for k, v in idx.params.items() if int(v.v) == 3][0]  # (通常 -> AI_3, the BarrelBomb class)
        idx.params[key] = oead.aamp.Parameter(oead.S32(4))                      # (-> AI_4, 爆発)
    ph = aamp(src, 'Actor/Physics/BarrelBomb.bphysics')
    ps = ph.lists['ParamSet']
    sets = ps.lists['RigidBodySet'].lists
    for k in list(sets.keys()):
        if any(str(o.params['set_name'].v) == 'Atk' for o in sets[k].objects.values() if 'set_name' in o.params):
            del sets[k]
    head = [o for o in ps.objects.values() if 'use_rigid_body_set_num' in o.params][0]
    head.params['use_rigid_body_set_num'] = oead.aamp.Parameter(oead.S32(len(sets)))
    for s in sets.values():
        for rb in s.lists.values():
            for o in rb.objects.values():
                if 'layer' in o.params and str(o.params['layer'].v) == 'EntityObject':
                    setp(o, 'layer', 'EntityNoHit')
                    setp(o, 'motion_type', 'Keyframed')
                    setp(o, 'navmesh', 'NOT_USE')
    for f in ('Actor/ActorLink/BarrelBomb.bxml', 'Actor/AIProgram/BarrelBomb.baiprog', 'Actor/Physics/BarrelBomb.bphysics'):
        del w.files[f]
    w.files[f'Actor/ActorLink/{BOOM_ACTOR}.bxml'] = link.to_binary()
    w.files['Actor/AIProgram/CoopBoom.baiprog'] = ai.to_binary()
    w.files['Actor/Physics/CoopBoom.bphysics'] = ph.to_binary()
    if chem is not None:
        del w.files['Actor/Chemical/BarrelBomb.bchemical']
        w.files['Actor/Chemical/CoopBoom.bchemical'] = chem.to_binary()
    _, data = w.write()
    with open_new(os.path.join(OUT, 'Actor', 'Pack', f'{BOOM_ACTOR}.sbactorpack')) as f:
        f.write(oead.yaz0.compress(data))
    return len(data)


HORSE_PREFIX = 'Dm_CoopH_'


def horse_body_for(acc):
    """The horse body whose AS list an accessory (mane, saddle, reins) plays: the large / donkey ones have their own."""
    if '00L' in acc:
        return 'GameRomHorse00L'
    if '00S' in acc:
        return 'GameRomHorse00S'
    return 'GameRomHorse01'


HAIR_ACTOR = 'Dm_CoopA_Armor_Default_Head'  # (the avatar's hair: Link's bare-head 'armor')
LOWER_DEFAULT_ACTOR = 'Dm_CoopA_Armor_Default_Lower'  # (the avatar's bare legs/shorts: 'no trousers' armor)
UPPER_DEFAULT_ACTOR = 'Dm_CoopA_Armor_Default_Upper'  # (the chest strap Belt_B: 'no shirt' armor)
HAIR_CLOTH = '--no-hair-cloth' not in sys.argv  # (off switch: hair puppet without its cloth sway)
# (2026-12-04, issue #30) Mod-look hair puppets use the look's own Armor_Default_Head cloth (e.g. Zelda's Ballad:
# Npc_Zelda_Miko.bphysics/.hkcl for Hair_1_C..Hair_5_C). Off: SAVAGEWIND_COOP_LOOKHAIRCLOTH=0 (use game's cloth).
LOOK_HAIR_CLOTH = os.environ.get('SAVAGEWIND_COOP_LOOKHAIRCLOTH') != '0'
# (2026-12-12, the user's recording 12:56: the partner's exhausted Zelda bent over, a hair chunk stayed up behind her
# shoulders; her own hair fine.) Zelda's hair physics (Npc_Zelda_Miko) has support bones (bphyssb: Hair_1_C,
# Hair_Help_1, Hair_1_L/R... follow Head/Neck); the cloth-only copy dropped them, so the copy's hair root stayed in its
# rest pose (measured: its Hair_5_C in the Head frame took only 2 fixed values, her own hundreds). Hair puppets now keep
# the support bones. SAVAGEWIND_COOP_HAIRSSB=0 (at overlay build): off.
HAIR_SUPPORT_BONE = os.environ.get('SAVAGEWIND_COOP_HAIRSSB') != '0'
# (2026-12-02 figures2) armor puppets with their armor's cloth (caps, hoods, capes): see make_pack
ARMOR_CLOTH = '--no-armor-cloth' not in sys.argv and os.environ.get('SAVAGEWIND_COOP_ARMORCLOTH') != '0'
ARM_WAIT = '--no-arm-wait' not in sys.argv  # (the armor puppets' "Wait" without the bone-tested transition)
# (2026-12-01 idlehair) A figure's "Wait" never starts a random idle fidget by itself: its tree picked one of
# Random_Nml_Wait_Nemui / RelaxUpper / Kinnikujiman at random (TypeIndex 48 nodes), independently of the player it shows
# (and of its own armor / hair puppets). runtime/coop/astree.inc plays the player's own fidget (CoopIdleSleepy / Relax /
# Flex) when the sender's face slot shows it. SAVAGEWIND_COOP_IDLESYNC=0 (build + runtime): the player's Wait as before.
IDLE_SYNC = os.environ.get('SAVAGEWIND_COOP_IDLESYNC') != '0'
# (2026-12-01 idlehair) Actor/AS/Player_*.bas are cached by path, so every figure on a PC ran the LOCAL player's files:
# on a Zelda PC Link's figure played her Player_Wait.bas (clip Girly_Wait, not in its animation), elsewhere Zelda's
# figure played the game's (Nml_Wait). Files a look changes get a renamed copy per figure look (CoopV_ = the game's,
# CoopM_ / CoopA_... = that look's). SAVAGEWIND_COOP_LOOKASFILES=0 (build): the plain shared paths as before.
LOOK_AS_FILES = os.environ.get('SAVAGEWIND_COOP_LOOKASFILES') != '0'
AS_LOOK_DIFF = set()  # plain AS file names ('Player_Wait') some look's GameROMPlayer changes (set in main)


def wait_without_fidget(data):
    """A Player_Wait.bas copy whose random-fidget branch is never taken: an element with two children, the first
    reaching only Random_* clips, the second none, takes the second both times. None when nothing matched."""
    pio = oead.aamp.ParameterIO.from_binary(data)
    els = [e for _, e in pio.lists['Elements'].lists.items()]

    def clips(i, seen):
        if i in seen or not 0 <= i < len(els):
            return set()
        seen.add(i)
        e = els[i]
        p = e.objects['Parameters'].params
        out = {str(p['FileName'].v)} if 'FileName' in p and str(p['FileName'].v) else set()
        if 'Children' in e.objects:
            for _, c in e.objects['Children'].params.items():
                out |= clips(int(c.v), seen)
        return out
    fixed = 0
    for e in els:
        if 'Children' not in e.objects or len(e.objects['Children'].params) != 2:
            continue
        ch = e.objects['Children']
        c0, c1 = clips(int(ch.params['Child0'].v), set()), clips(int(ch.params['Child1'].v), set())
        if c0 and all(c.startswith('Random_') for c in c0) and not any(c.startswith('Random_') for c in c1):
            ch.params['Child0'] = ch.params['Child1']  # (a copy keeps the Int type)
            fixed += 1
    return pio.to_binary() if fixed else None


def figure_as_files(player, is_mod_look, look):
    """(idlehair) {plain AS file name: (the figure's own file name, data)} for a figure of that look."""
    src = ANIM_SETS['gp_sarc'] if is_mod_look and ANIM_SETS else player
    tag = look_tag(look) if is_mod_look else 'V'
    own = {}
    for fn in sorted(AS_LOOK_DIFF) if LOOK_AS_FILES else ():
        f = src.get_file(f'Actor/AS/{fn}.bas')
        if f is not None:
            own[fn] = (f'Coop{tag}_{fn}', bytes(f.data))
    if IDLE_SYNC:
        base = own['Player_Wait'][1] if 'Player_Wait' in own else bytes(src.get_file('Actor/AS/Player_Wait.bas').data)
        calm = wait_without_fidget(base)
        if calm is not None:
            own['Player_Wait'] = (f'Coop{tag}_Player_Wait', calm)
    return src, tag, own
HORSE_CLOTH = '--no-horse-cloth' not in sys.argv  # (off switch: puppets without swaying hair/reins)


# (2026-12-10, HAIRMERGED, GitHub #104 bug 6: "the partner's hair comes loose from the head" when exhausted) A look
# from SWMM's packed copy (zelda's Ballad in SWMM 0.2.x zips) loses its packed non-model files when the launcher converts
# it (`.coop_swmm_packed.txt` lists them); later builds get only --swmm-merged-sets, and a look under another character
# mod never takes merged files (TOPONLY). Its hair puppet then fell back to the GAME's hair cloth (Link's 11 strands on
# Hair_A..J): Zelda's model has none of those bones, so her hair (Hair_1_C..5_C) stayed in its rest pose, sticking out
# when she bent over. Now the hair actor's files the look packed are taken from SWMM's merged copy of the hair pack, file
# by file: its ActorLink and the physics / cloth / support bones it names (Zelda: Npc_Zelda_Miko), or only the cloth
# file it changed (Linkle: Armor_Default_Head.hkcl). A merged file is the top mod's: when two looks change the same hair
# file, the lower look gets the higher one's (logged). SAVAGEWIND_COOP_HAIRMERGED=0: off.
SWMM_MERGED_ANY = None


def _hair_from_merged(real, game_raw):
    """The look's packed hair-actor files out of SWMM's merged pack, laid over the game's pack (raw SARC), or None."""
    if not SWMM_MERGED_ANY or not LOOK_SRC_DIRS:
        return None
    packed = set()
    for d in LOOK_SRC_DIRS:
        packed |= SWMM_PACKED_OTHERS.get(os.path.normcase(os.path.abspath(d)), (set(),))[0]
        try:
            with open(os.path.join(d, SWMM_PACKED_LIST), encoding='utf-8') as fh:
                packed |= {ln.strip() for ln in fh.read().splitlines()[1:] if ln.strip()}
        except OSError:
            pass
    if not packed:
        return None
    mp = os.path.join(SWMM_MERGED_ANY, 'Actor', 'Pack', f'{real}.sbactorpack')
    if not os.path.isfile(mp):
        return None
    try:
        ms = oead.Sarc(unyaz(open(mp, 'rb').read()))
        gs = oead.Sarc(unyaz(game_raw))
    except (OSError, RuntimeError, ValueError):
        return None
    inner = {f.name for f in ms.get_files()}
    take = set()
    link = f'Actor/ActorLink/{real}.bxml'
    if (f'Actor/Pack/{real}.bactorpack' in packed or link in packed) and link in inner:
        take.add(link)
        try:
            pu = str(oead.aamp.ParameterIO.from_binary(bytes(ms.get_file(link).data))
                     .objects['LinkTarget'].params['PhysicsUser'].v)
        except (KeyError, RuntimeError, ValueError):
            pu = ''
        if pu and pu != 'Dummy':
            take |= {n for n in inner if n == f'Actor/Physics/{pu}.bphysics' or
                     (n.startswith(('Physics/Cloth/', 'Physics/SupportBone/')) and f'/{pu}/' in n)}
    for r in packed:  # (inner files packed on their own: Linkle's Physics/Cloth/Armor_Default/Armor_Default_Head.hkcl)
        if r in inner and r.startswith(('Physics/Cloth/', 'Actor/Physics/', 'Physics/SupportBone/')):
            take.add(r)
    if not take:
        return None
    w = oead.SarcWriter.from_sarc(gs)
    for n in sorted(take):
        w.files[n] = bytes(ms.get_file(n).data)
    print(f'look hair from SWMM\'s merged overlay ({real}): ' + ', '.join(sorted(take)))
    return bytes(w.write()[1])


def swmm_hair_to_looks(look_specs):
    """(HAIRMERGED) The local player's own hair too: a normally installed look ships its Armor_Default_Head pack in its
    look folder (coop_lookN/Actor/Pack), so its player's hair sways with the look's cloth; a SWMM-packed look under
    another character mod never got it (in co-op her own hair was rigid, unlike solo). Its derived hair pack (the
    game's, with the look's own hair files from SWMM's merged pack) goes into the look's folder like a top look's."""
    global LOOK_SRC_DIRS
    if not SWMM_MERGED_ANY or os.environ.get('SAVAGEWIND_COOP_HAIRMERGED') == '0':
        return
    real = HAIR_ACTOR[len('Dm_CoopA_'):]
    keep = LOOK_SRC_DIRS
    try:
        for name, d, _s in look_specs:
            dst = os.path.join(d, 'Actor', 'Pack', f'{real}.sbactorpack')
            if not os.path.isdir(d) or os.path.isfile(dst):
                continue
            LOOK_SRC_DIRS = [d]
            game_raw = open(os.path.join(GAME, 'Actor', 'Pack', f'{real}.sbactorpack'), 'rb').read()
            raw = _hair_from_merged(real, game_raw)
            if raw is None:
                continue
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open_new(dst) as fh:
                fh.write(bytes(oead.yaz0.compress(raw)))
            print(f'mods: look {name}: its own hair actor ({real}) from SWMM\'s merged overlay, for its player too')
    finally:
        LOOK_SRC_DIRS = keep


def look_hair_pack(real):
    """(2026-12-04, issue #30) The look's own hair actor pack (Armor_Default_Head) laid over the game's pack, plus any
    BNP deepmerge patches or loose Actor/Physics / Physics/Cloth overrides. Returns (oead.Sarc, is_custom)."""
    game_path = os.path.join(GAME, 'Actor', 'Pack', f'{real}.sbactorpack')
    game_raw = open(game_path, 'rb').read()
    pack_raw = game_raw
    custom = False
    if LOOK_HAIR_CLOTH and LOOK_SRC_DIRS:
        rel = f'Actor/Pack/{real}.sbactorpack'
        mod_raw = None
        for d in LOOK_SRC_DIRS:
            p = os.path.join(d, 'Actor', 'Pack', f'{real}.sbactorpack')
            if os.path.isfile(p):
                mod_raw = open(p, 'rb').read()
                break
            pd = os.path.join(d, 'Pack')
            if os.path.isdir(pd):
                for fn in sorted(os.listdir(pd)):
                    if not fn.endswith('.pack'):
                        continue
                    try:
                        f = oead.Sarc(open(os.path.join(pd, fn), 'rb').read()).get_file(rel)
                        if f is not None:
                            mod_raw = bytes(f.data)
                            break
                    except Exception:  # (#69: oead.InvalidDataError too)
                        pass
                if mod_raw is not None:
                    break
        if mod_raw is None and os.environ.get('SAVAGEWIND_COOP_HAIRMERGED') != '0':
            mod_raw = _hair_from_merged(real, game_raw)
        if mod_raw is not None:
            try:
                pack_raw = _merge_sarc(game_raw, mod_raw)
                custom = True
            except (RuntimeError, ValueError):
                pack_raw = game_raw
        if DEEPMERGE and any(k[0] == rel for k in DEEPMERGE):
            m2, _done = apply_deepmerge_sarc(pack_raw, DEEPMERGE, (rel,))
            if m2 is not None:
                pack_raw = m2
                custom = True
        try:
            rp_chk = oead.Sarc(unyaz(pack_raw))
            rl_f = rp_chk.get_file(f'Actor/ActorLink/{real}.bxml')
            if rl_f is not None:
                pu = str(oead.aamp.ParameterIO.from_binary(bytes(rl_f.data)).objects['LinkTarget'].params['PhysicsUser'].v)
                w = oead.SarcWriter.from_sarc(rp_chk)
                loose_changed = False
                for d in LOOK_SRC_DIRS:
                    bp = os.path.join(d, 'Actor', 'Physics', f'{pu}.bphysics')
                    if os.path.isfile(bp):
                        w.files[f'Actor/Physics/{pu}.bphysics'] = open(bp, 'rb').read()
                        loose_changed = True
                        break
                bp_bytes = w.files.get(f'Actor/Physics/{pu}.bphysics')
                if bp_bytes is not None:
                    pio = oead.aamp.ParameterIO.from_binary(bytes(bp_bytes))
                    cl = pio.lists['ParamSet'].lists.get('Cloth')
                    if cl is not None and 'ClothHeader' in cl.objects and 'cloth_setup_file_path' in cl.objects['ClothHeader'].params:
                        hp = str(cl.objects['ClothHeader'].params['cloth_setup_file_path'].v)
                        for d in LOOK_SRC_DIRS:
                            cp = os.path.join(d, 'Physics', 'Cloth', *hp.split('/'))
                            if os.path.isfile(cp):
                                w.files[f'Physics/Cloth/{hp}'] = open(cp, 'rb').read()
                                loose_changed = True
                                break
                if loose_changed:
                    out = bytes(w.write()[1])
                    pack_raw = bytes(oead.yaz0.compress(out)) if bytes(pack_raw[:4]) == b'Yaz0' else out
                    custom = True
        except (RuntimeError, ValueError, KeyError, OSError):
            pass
    rp = oead.Sarc(unyaz(pack_raw))
    if custom:
        try:
            rl_f = rp.get_file(f'Actor/ActorLink/{real}.bxml')
            pu = str(oead.aamp.ParameterIO.from_binary(bytes(rl_f.data)).objects['LinkTarget'].params['PhysicsUser'].v)
            bp_f = rp.get_file(f'Actor/Physics/{pu}.bphysics')
            pio = oead.aamp.ParameterIO.from_binary(bytes(bp_f.data))
            ps = pio.lists['ParamSet']
            flags = next(iter(ps.objects.values()))
            assert flags.params['use_cloth'].v and 'Cloth' in ps.lists
            hp = str(ps.lists['Cloth'].objects['ClothHeader'].params['cloth_setup_file_path'].v)
            assert rp.get_file(f'Physics/Cloth/{hp}') is not None
        except Exception:
            return oead.Sarc(unyaz(game_raw)), False
    return rp, custom


def cloth_physics(w, t, rp, rl, real, own=None, cloth_dir=None, keep_support=False):
    """(2026-11-14) The mane (mane, forelock and tail: Horse_Link_Mane*), reins and some saddles sway with Havok cloth
    (Actor/Physics/<x>.bphysics 'Cloth' list + Physics/Cloth/<x>/<x>.hkcl). A puppet with PhysicsUser Dummy hangs
    stiff. Give it a cloth-only copy (no rigid bodies, ragdoll, character controller or contact) under its own name;
    the hkcl keeps its path unless cloth_dir is given (hair puppets isolate their hkcl per look)."""
    pu = str(rl.params['PhysicsUser'].v)
    if pu == 'Dummy' or f'Actor/Physics/{pu}.bphysics' not in [f.name for f in rp.get_files()]:
        return
    pio = aamp(rp, f'Actor/Physics/{pu}.bphysics')
    ps = pio.lists['ParamSet']
    flags = next(iter(ps.objects.values()))
    if not flags.params['use_cloth'].v or 'Cloth' not in ps.lists:
        return
    ssb_src = None  # (keep_support) the support-bone file to copy, its new path
    if keep_support and flags.params['use_support_bone'].v and 'SupportBone' in ps.objects:
        sb = ps.objects['SupportBone']
        if 'support_bone_setup_file_path' in sb.params:
            p0 = str(sb.params['support_bone_setup_file_path'].v)
            if rp.get_file(f'Physics/SupportBone/{p0}') is not None:
                p1 = f'{cloth_dir}/{p0.rsplit("/", 1)[-1]}' if cloth_dir else p0
                setp(sb, 'support_bone_setup_file_path', p1)
                ssb_src = (p0, p1)
    for k, v in (('use_rigid_body_set_num', 0), ('use_ragdoll', False), ('use_support_bone', ssb_src is not None),
                 ('use_character_controller', False), ('use_contact_info', False), ('use_edge_rigid_body_num', 0)):
        if k in flags.params:
            setp(flags, k, v)
    if ssb_src:
        w.files[f'Physics/SupportBone/{ssb_src[1]}'] = bytes(rp.get_file(f'Physics/SupportBone/{ssb_src[0]}').data)
        print(f'hair support bones kept: {ssb_src[1]}')
    for k in list(ps.objects.keys()):
        if k == oead.aamp.Name('SupportBone') and not ssb_src:
            del ps.objects[k]
    for k in list(ps.lists.keys()):
        if k != oead.aamp.Name('Cloth'):
            del ps.lists[k]
    orig_hkcl = None
    if 'ClothHeader' in ps.lists['Cloth'].objects:
        ch = ps.lists['Cloth'].objects['ClothHeader']
        if 'cloth_setup_file_path' in ch.params:
            orig_hkcl = str(ch.params['cloth_setup_file_path'].v)
            if cloth_dir:
                base_hkcl = orig_hkcl.rsplit('/', 1)[-1]
                setp(ch, 'cloth_setup_file_path', f'{cloth_dir}/{base_hkcl}')
    own = own or f'CoopH_{pu}'
    setp(t, 'PhysicsUser', own)
    w.files[f'Actor/Physics/{own}.bphysics'] = pio.to_binary()
    ref_f = rp.get_file(f'Physics/Cloth/{orig_hkcl}') if (cloth_dir and orig_hkcl) else None
    if ref_f is not None:
        w.files[f'Physics/Cloth/{cloth_dir}/{orig_hkcl.rsplit("/", 1)[-1]}'] = bytes(ref_f.data)
    else:
        for f in rp.get_files():
            if f.name.startswith('Physics/Cloth/'):
                dst_f = f'Physics/Cloth/{cloth_dir}/{f.name.rsplit("/", 1)[-1]}' if cloth_dir else f.name
                w.files[dst_f] = bytes(f.data)


def make_horse_pack(stole, real, body):
    """(2026-11-14) The other player's horse (runtime/coop/horse.inc): Dm_CoopH_<real> is a physics-free puppet (AI
    DemoDummy, profile NPC, like the avatar) with the real actor's model and the horse body's AS list and AS files, so
    it plays the horse's own AS (Move_Gear2, Jump_Gear3...) sent by the other game. The real horse is a Horse actor
    with AI and physics; the puppet only shows it. Mane / saddle / reins are separate actors in the game (bound to the
    horse's skeleton in code): each gets a puppet of its own with the BODY's AnmTarget and AS list, playing the same AS
    in the same frame (like the armor puppets on the avatar). real: e.g. GameRomHorse01, Horse_Link_Mane_03,
    GameRomHorseSaddle_01; body: the body pack whose AS list it plays."""
    name = HORSE_PREFIX + real
    rp = oead.Sarc(oead.yaz0.decompress(open(game_file('Actor', 'Pack', f'{real}.sbactorpack'), 'rb').read()))
    bp = oead.Sarc(oead.yaz0.decompress(open(game_file('Actor', 'Pack', f'{body}.sbactorpack'), 'rb').read()))
    rl = aamp(rp, f'Actor/ActorLink/{real}.bxml').objects['LinkTarget']
    bl = aamp(bp, f'Actor/ActorLink/{body}.bxml').objects['LinkTarget']
    model_user, as_user = str(rl.params['ModelUser'].v), str(bl.params['ASUser'].v)
    body_model_user = str(bl.params['ModelUser'].v)
    w = oead.SarcWriter.from_sarc(stole)
    w.files.clear()
    link = aamp(stole, 'Actor/ActorLink/Dm_PlayerStole2.bxml')
    t = link.objects['LinkTarget']
    setp(t, 'GParamUser', name)
    setp(t, 'ProfileUser', 'NPC')  # (the avatar's class: the NPC input hook keeps our AS inputs, coop/astree.inc)
    setp(t, 'ElinkUser', 'Dummy')
    own_model, own_as = f'CoopH_{real}', f'CoopH_{as_user}'  # (own names: resources are cached by path)
    mane_collar = real != body and real.startswith('Horse_Link_Mane')
    if mane_collar:  # (its own list: the body's + the mane's Collar* AS, below)
        own_as = f'CoopH_{as_user}_{real}'
    setp(t, 'ModelUser', own_model)
    setp(t, 'ASUser', own_as)
    gparam = aamp(stole, 'Actor/GeneralParamList/Dm_PlayerStole2.bgparamlist')
    setp(gparam.objects['Event'], 'VisibleOffActor1', '')
    w.files['Actor/AIProgram/DemoDummy.baiprog'] = bytes(stole.get_file('Actor/AIProgram/DemoDummy.baiprog').data)
    models = aamp(rp, f'Actor/ModelList/{model_user}.bmodellist')
    setp(models.objects['Attention'], 'IsEnableAttention', False)  # (no lock-on target, no "talk" prompt)
    if real != body:  # an accessory: the body's animation targets (slots), so the body's AS bind to its bones
        bm = aamp(bp, f'Actor/ModelList/{body_model_user}.bmodellist')
        models.lists['AnmTarget'] = bm.lists['AnmTarget']
    w.files[f'Actor/ModelList/{own_model}.bmodellist'] = models.to_binary()
    if mane_collar:
        # (2026-11-14, horse coat) The mane's colour: the real mane plays its own "Collar[_Coward...]" AS (shader
        # params, Horse_Link_Mane_Animation) at the body's coat frame (runtime/coop/horse.inc horse_coat). The puppet
        # gets the body's AS list plus the mane's Collar* defines (sorted by name: the game binary-searches them), the
        # mane's anim resources and its Collar AS files.
        aslist = aamp(bp, f'Actor/ASList/{as_user}.baslist')
        ml = aamp(rp, f'Actor/ASList/{str(rl.params["ASUser"].v)}.baslist')
        reses = aslist.lists['AddReses'].objects
        have = {str(o.params['Anim'].v) for _, o in reses.items()}
        for _, o in ml.lists['AddReses'].objects.items():
            if str(o.params['Anim'].v) not in have:
                reses[f'AddRes_{len(reses)}'] = o
        defines = aslist.lists['ASDefines'].objects
        rows = [(str(o.params['Name'].v), str(o.params['Filename'].v)) for _, o in defines.items()]
        rows += [(str(o.params['Name'].v), str(o.params['Filename'].v)) for _, o in ml.lists['ASDefines'].objects.items()
                 if str(o.params['Name'].v).startswith('Collar')]
        rows.sort(key=lambda r: r[0].encode())
        defines.clear()
        for i, (nm, fn) in enumerate(rows):
            d = oead.aamp.ParameterObject()
            d.params['Name'] = oead.aamp.Parameter(oead.FixedSafeString64(nm))
            d.params['Filename'] = oead.aamp.Parameter(oead.FixedSafeString64(fn))
            defines[f'ASDefine_{i}'] = d
        w.files[f'Actor/ASList/{own_as}.baslist'] = aslist.to_binary()
        for f in rp.get_files():
            if f.name.startswith('Actor/AS/') and '_Collar' in f.name:
                w.files[f.name] = bytes(f.data)
    else:
        w.files[f'Actor/ASList/{own_as}.baslist'] = bytes(bp.get_file(f'Actor/ASList/{as_user}.baslist').data)
    for f in bp.get_files():
        if f.name.startswith('Actor/AS/'):
            w.files[f.name] = bytes(f.data)
    if real != body and HORSE_CLOTH:
        cloth_physics(w, t, rp, rl, real)
    w.files[f'Actor/ActorLink/{name}.bxml'] = link.to_binary()
    w.files[f'Actor/GeneralParamList/{name}.bgparamlist'] = gparam.to_binary()
    _, data = w.write()
    os.makedirs(os.path.join(OUT, 'Actor', 'Pack'), exist_ok=True)
    with open_new(os.path.join(OUT, 'Actor', 'Pack', f'{name}.sbactorpack')) as f:
        f.write(oead.yaz0.compress(data))
    return len(data)


def horse_variants():
    """(real actor, body pack) for every horse body, mane (not the Grabbed ones: wild animals held by the mane) saddle
    and reins in the player's files."""
    out = []
    for f in pack_names():
        n = f[:-len('.sbactorpack')] if f.endswith('.sbactorpack') else ''
        if re.match(r'^GameRomHorse(?!Saddle_|Reins_)\w+$', n) or n == 'GameRomHorse':
            out.append((n, n))
        elif re.match(r'^(Horse_Link_Mane(_\w+)?|GameRomHorseSaddle_\w+|GameRomHorseReins_\w+)$', n) and 'Grabbed' not in n:
            out.append((n, horse_body_for(n)))
        elif MOUNTS and re.match(MOUNT_RE, n):
            out.append((n, n))
    return out


# (2026-11-19, coop-horse2) Other mounts the partner rides, shown the same way (runtime/coop/horse.inc mount kinds):
# sand seals, Prince Sidon, the Master Cycle, and the wild deer / does / bears a player can jump on. Each puppet has
# the real actor's model and its own AS list. --no-mounts: none of these.
MOUNTS = '--no-mounts' not in sys.argv
MOUNT_RE = r'^(Animal_Sunazarashi\w*|Npc_ZoraB001|GameROMMotorcycle|Animal_(Deer|Doe|Bear)_[A-Z])$'


AVATAR_PHYSICS = None  # (main: the avatar's body, from Mannequin.bphysics)
HORSE_BODY_ACTOR = 'Dm_CoopHorseBody'  # (2026-11-14: the partner's horse's collision body; runtime/coop/horse.inc)
HORSE_BODY_PHYSICS = None  # (main: horse_body_physics())
BODY_ACTOR = 'Dm_CoopBody'  # (the avatar's collision body: physics only, no model; runtime/coop/objects.inc)
BOLTFX_ACTOR = 'Dm_CoopBoltFx'  # (#31-a: a storm's warning sparks on the partner's gear: effects only, ElinkUser Chemical; runtime/coop/avatarbolt.inc)
# (2026-12-13, PARTNERSND3) model-less sound helpers: actor name -> the sound set (SLink user) it carries
SOUND_HELPERS = {'Dm_CoopEatSnd': 'PauseMenuPlayer', 'Dm_CoopBombSnd': 'RemoteBomb', 'Dm_CoopMagneSnd': 'Item_Magnetglove'}
GLIDEFX_ACTOR = 'Dm_CoopGlideFx'  # (the paraglider's wind while the avatar glides: effects only; runtime/coop/avatar.inc)
AVATAR_FX_ACTOR = 'Dm_CoopLinkF'  # (2026-11-14: Dm_CoopLinkE with the player's effect set Player_GameRom; runtime/coop/avatarfx.inc)
AVATAR_SND_ACTOR = 'Dm_CoopLinkS'  # (2026-11-14: Dm_CoopLinkF + the player's sound set GameROMPlayer; runtime/coop/avatarsnd.inc)
STEP_ACTOR = 'Dm_CoopStep'  # (2026-11-14: the avatar's footsteps: sound set PlayerFootStep only; runtime/coop/avatarsnd.inc)
PUPPET_SLINK = {}  # (main) weapon puppet name -> its real weapon's ActorLink SlinkUser
ELINK_WEAPONS = True
PUPPET_ELINK = {}  # (main) melee weapon puppet name -> its real weapon's ActorLink ElinkUser (2026-11-16)


def v3(x, y, z):
    v = oead.Vector3f()
    v.x, v.y, v.z = x, y, z
    return v


def horse_body_physics():
    """The avatar body's Keyframed capsule (layer EntityObject) made horse-sized: lying along +z (the horse's forward),
    0.55 m thick, from the chest (z 1.1) to the rump (z -0.8) at 1.25 m (a real horse's Body capsule: r 0.5, 2.3 m)."""
    pio = oead.aamp.ParameterIO.from_binary(avatar_physics())
    rb = pio.lists['ParamSet'].lists['RigidBodySet'].lists['RigidBodySet_0'].lists['RigidBody_0']
    body = rb.objects[oead.aamp.Name(948250248)]
    body.params['center_of_mass'] = oead.aamp.Parameter(v3(0.0, 1.25, 0.15))
    body.params['bounding_center'] = oead.aamp.Parameter(v3(0.0, 1.25, 0.15))
    body.params['bounding_extents'] = oead.aamp.Parameter(v3(1.1, 1.1, 3.0))
    sh = rb.objects['ShapeParam_0']
    sh.params['translate_0'] = oead.aamp.Parameter(v3(0.0, 1.25, 1.1))
    sh.params['translate_1'] = oead.aamp.Parameter(v3(0.0, 1.25, -0.8))
    sh.params['radius'] = oead.aamp.Parameter(0.55)
    return pio.to_binary()


def avatar_physics():
    """Mannequin.bphysics (one Keyframed capsule, layer EntityObject) with navmesh cutting off."""
    mq = oead.Sarc(oead.yaz0.decompress(open(game_file('Actor', 'Pack', 'Mannequin_001_Head.sbactorpack'), 'rb').read()))
    pio = oead.aamp.ParameterIO.from_binary(bytes(mq.get_file('Actor/Physics/Mannequin.bphysics').data))
    rb = pio.lists['ParamSet'].lists['RigidBodySet'].lists['RigidBodySet_0'].lists['RigidBody_0']
    body = rb.objects[oead.aamp.Name(948250248)]
    setp(body, 'navmesh', 'NOT_USE')  # (a moving player must not cut the nav mesh enemies walk on)
    # (2026-12-08, GitHub #91 bug 9: the partner's landings and wall bumps sounded like metal scraping) The mannequin's
    # capsule is Metal; people's bodies are Undefined (no contact sound of their own). Footsteps come from the co-op
    # (snd), with the ground's material. SAVAGEWIND_COOP_AVATARMETAL=1 at build time keeps Metal.
    if os.environ.get('SAVAGEWIND_COOP_AVATARMETAL') != '1':
        shape = rb.objects[oead.aamp.Name('ShapeParam_0')] if oead.aamp.Name('ShapeParam_0') in rb.objects else None
        if shape is not None:
            for k in ('material', 'sub_material'):
                if oead.aamp.Name(k) in shape.params:
                    setp(shape, oead.aamp.Name(k), 'Undefined')
    # (2026-12-09, GitHub #104 bug 1: "walking close to a wall you hear a stone block scraping against it; also on
    # slopes") The capsule still slid along walls and rising ground (it is moved, not pushed back), and a sliding
    # contact plays the scrape. It only has to block the other Link: no_hit_ground / no_hit_water (RigidBodyParam)
    # leave terrain and water out of its contacts. SAVAGEWIND_COOP_BODYGROUNDHIT=1 at build time: as before.
    if os.environ.get('SAVAGEWIND_COOP_BODYGROUNDHIT') != '1':
        setp(body, oead.aamp.Name(2477464947), True)  # no_hit_ground
        setp(body, oead.aamp.Name(3245667251), True)  # no_hit_water
    return pio.to_binary()


# (2026-11-28) Mods: SWMM (https://github.com/ustruct/SWMM, --mods <dir>) and Savage Wind 0.7.0's Mods tab
# (--mods-root <data_root>, reading <root>/mods.txt + <root>/mods/*). MOD_LAYERS holds (host_dir, skip_ignored_top,
# label) tuples in priority order, highest first: SWMM first (matching Savage Wind 0.7.0's own layer 0 priority),
# then enabled Mods-tab mods in mods.txt order. Every game file this script reads comes from the highest-priority
# layer that changes it, the co-op ActorInfo is built on top of it, and the remaining files are hard-linked (copied
# across drives) into the overlay. The linked files are listed in coop_mod_files.txt and removed on the next run.
MOD_LAYERS = []  # [(host_dir, skip_ignored_top, label), ...]
MOD_LIST = 'coop_mod_files.txt'


def is_ignored_top_file(name):
    """Matches runtime/mods.c mods_is_ignored_top_file()."""
    low = name.lower()
    return (low.startswith(('readme', 'license')) or
            low in ('info.json', 'meta.json', 'rules.txt', '.ds_store', 'thumbs.db') or
            low.endswith(('.md', '.py', '.bat', '.sh', '.ps1')))


def find_romfs_subdir(mod_dir):
    """Matches runtime/mods.c mod_find_entry_ci(dir, 'romfs', want_dir=True)."""
    best_name, best_path, best_rank = None, None, -1
    try:
        entries = os.listdir(mod_dir)
    except OSError:
        return None
    for name in entries:
        if name.startswith('.') or name.lower() != 'romfs':
            continue
        cand = os.path.join(mod_dir, name)
        if not os.path.isdir(cand):
            continue
        rank = 2 if name in ('romfs', 'RomFS') else 1
        if rank > best_rank or (rank == best_rank and name < best_name):
            best_rank, best_name, best_path = rank, name, cand
    return best_path


def modstab_layers(root):
    """Enabled mods from Savage Wind 0.7.0's Mods tab (<root>/mods.txt + <root>/mods/*), highest priority first.
    Matches runtime/mods.c: only entries listed as `1 <id>` in mods.txt whose folder exists in mods/ are active."""
    mods_dir = os.path.join(root, 'mods')
    txt_path = os.path.join(root, 'mods.txt')
    if not os.path.isdir(mods_dir) or not os.path.isfile(txt_path):
        return []
    try:
        raw = open(txt_path, 'rb').read().decode('utf-8', 'replace')
    except OSError:
        return []
    if raw.startswith('\ufeff'):
        raw = raw[1:]
    seen = set()
    layers = []
    for line in raw.splitlines():
        s = line.lstrip(' \t\r\n')
        if not s or s[0] in ('#', ';'):
            continue
        if len(s) < 3 or s[0] not in ('0', '1') or s[1] not in (' ', '\t'):
            continue
        enabled = s[0] == '1'
        mod_id = s[2:].strip(' \t\r\n')
        if not mod_id or mod_id in seen or mod_id.startswith('.') or '/' in mod_id or '\\' in mod_id:
            continue
        seen.add(mod_id)
        if not enabled:
            continue
        mod_dir = os.path.join(mods_dir, mod_id)
        if not os.path.isdir(mod_dir):
            continue
        romfs = find_romfs_subdir(mod_dir)
        if romfs:
            layers.append((romfs, False, f'ModsTab:{mod_id}'))
        else:
            layers.append((mod_dir, True, f'ModsTab:{mod_id}'))
    return layers


def game_file(*parts):
    for layer_dir, skip_top, _label in MOD_LAYERS:
        if len(parts) == 1 and skip_top and is_ignored_top_file(parts[0]):
            continue
        m = os.path.join(layer_dir, *parts)
        if os.path.isfile(m) and not (m.endswith('.pack') and not pack_file_ok(m)):  # (#69: a stub .pack)
            return m
    return os.path.join(GAME, *parts)


def pack_names():
    names = set(os.listdir(os.path.join(GAME, 'Actor', 'Pack')))
    for layer_dir, _skip_top, _label in MOD_LAYERS:
        ap = os.path.join(layer_dir, 'Actor', 'Pack')
        if os.path.isdir(ap):
            names |= {f for f in os.listdir(ap) if f.endswith('.sbactorpack')}
    return sorted(names)


# (2026-11-28) Mod looks: each player picks "Link" or the mods' look (Options > Co-op "Your look"; GitHub issue #6:
# one player Linkle, the other Link). The mods' files for Link's body and armor models (LOOK: the model folders they
# replace, e.g. Link, Armor_001) are NOT put at their plain names. They go to
#   coop_look/<path>         read by the game in place of <path> when this player's own look is the mods' one
#                            (runtime/services/fs.c; also the mods' Link voice bank)
#   Model/CoopM_<n>...       the partner figures of players with the mods' look (Dm_CoopLinkS_M, Dm_CoopM_<armor>)
#   Model/CoopV_<n>...       the game's own model, for the partner figures of players with Link's look
#                            (Dm_CoopLinkS, Dm_CoopA_<armor>; the plain name may be the mods' one on this PC)
# The copies' folder names keep the plain name's LENGTH (Armor_001 -> CoopV_001 / CoopM_001, Link -> LnkV / LnkM)
# and the name inside each file is renamed to match (look_copy): the game keeps loaded models by that inner name and
# refuses a model whose inner name isn't its folder's (2026-11-28 test_look.sh). The runtime gives a copy the game's
# RSTB size of the plain name (runtime/services/fs.c rstb_overlay).
LOOK = set()
LOOK_DIR = 'coop_look'
LOOK_SOUNDS = ('Sound/Resource/PlayerVoice.bars',)
LOOK_RE = re.compile(r'^Model/(Link|Armor_\w+?)(\.Tex)?\.sbfres$')


# Look models can also sit inside a pack: Linkle's body (Model/Link) and underwear (Model/Armor_Default) are in the
# mods' Pack/TitleBG.pack, so every player on that PC was Linkle. Such a pack goes to coop_look/Pack/ for the mods'
# look, and the plain path gets a copy of the mods' pack with only its look files (body, armor, paraglider, player
# animations, GameROMPlayer, armor actor packs, player voice) put back to the game's, so the rest of the mods' pack
# (maps, other mods' merges) stays for everyone.
LOOK_PACK_RE = re.compile(
    r'^(Model/(Link|Armor_\w+?|Item_Parastole\w*?|Player_Animation(_NoFace)?|Motorcycle_Animation|Custom_[^/]+)(\.Tex)?\.sbfres'
    r'|Actor/Pack/Armor_\w+\.sbactorpack'
    r'|Sound/Resource/PlayerVoice\.bars)$'
)
LOOK_EXTRA_RE = re.compile(
    r'^(Model/(Player_Animation(_NoFace)?|Motorcycle_Animation|Custom_[^/]+|Item_Parastole\w*?)(\.Tex)?\.sbfres'
    r'|Actor/Pack/Armor_\w+\.sbactorpack'
    r'|Physics/Cloth/Armor_\w+/.+'
    + (r'|UI/StockItem/(Armor_|PlayerStole|Obj_Head_)[^/]*\.sbitemico' if os.environ.get('SAVAGEWIND_COOP_LOOKICONS') != '0'
       else '') + r')$'  # (#96: the icons of what the player wears; LOOK_ICON_RE)
)
# (2026-12-01 hairglider) A look's own paraglider (Zelda's Ballad changes Item_Parastole2.Tex in its TitleBG.pack).
# The local player gets it from the look's pack / folder (plain name). The partner's glider puppet used the plain name
# too, so on each PC every partner flew the glider of THIS PC's look. Now each look that changes the glider gets
# Model/Item_Parastole<tag> (same length, inner + texture names renamed) and its own puppet Dm_CoopGlider<tag>
# (runtime/coop/avatar.inc glider_actor); the vanilla puppet Dm_CoopGlider then uses the game's copy Item_ParastoleV.
# SAVAGEWIND_COOP_LOOKGLIDER=0 (when building): no per-look gliders, as before.
GLIDER_FOLDER = 'Item_Parastole2'
GLIDER_FILES = ('Item_Parastole2.sbfres', 'Item_Parastole2.Tex.sbfres')
GLIDER = None          # (set_look_globals) the look being built: {file: the mod's bytes} when it changes the glider
GLIDER_VARIANTS = {}   # glider puppet name -> (model folder, model list name) when it uses a renamed copy


def glider_folder(k):  # Item_Parastole2 -> Item_ParastoleV (the game's copy) / M (look 1) / A (look 2) ...: 15 chars
    return 'Item_Parastole' + ('V' if k <= 0 else look_tag(k))


def mod_glider(layer_dir):
    """{file: bytes} of a look's paraglider model + texture (loose or in its TitleBG.pack) when it differs from the
    game's, else None."""
    if os.environ.get('SAVAGEWIND_COOP_LOOKGLIDER') == '0':
        return None
    tb = os.path.join(GAME, 'Pack', 'TitleBG.pack')
    if not os.path.isfile(tb):
        return None
    gs = oead.Sarc(open(tb, 'rb').read())
    game = {}
    for n in GLIDER_FILES:
        g = gs.get_file('Model/' + n)
        if g is None:
            return None
        game[n] = bytes(g.data)
    mod = {}
    for n in GLIDER_FILES:
        p = os.path.join(layer_dir, 'Model', n)
        if os.path.isfile(p):
            mod[n] = open(p, 'rb').read()
    mp = os.path.join(layer_dir, 'Pack', 'TitleBG.pack')
    if len(mod) < len(GLIDER_FILES) and os.path.isfile(mp):
        try:
            ms = oead.Sarc(open(mp, 'rb').read())
            for n in GLIDER_FILES:
                f = ms.get_file('Model/' + n)
                if n not in mod and f is not None:
                    mod[n] = bytes(f.data)
        except Exception:  # (#69: oead.InvalidDataError too)
            pass
    if not any(unyaz(mod[n]) != unyaz(game[n]) for n in mod):
        return None
    for n in GLIDER_FILES:
        mod.setdefault(n, game[n])
    return mod, game
PACK_LOOKS = {}   # 'Pack/TitleBG.pack' -> {entry: the game's bytes} for the look files the mods' pack changes
PACK_MODELS = {}  # 'Link.sbfres' -> (the mods' bytes, the game's bytes) for look-folder models found in such packs
MOD_PLAYER_ANIM = None  # (mod_bytes, vanilla_bytes) when a mod changes Model/Player_Animation.sbfres
# (2026-11-30) BNP/0.7.0 packs converted by SWMM for an older game carry their own XLink2 effect/sound tables
# (ELink2DB/SLink2DB, smaller than 1.9.0's): merged into the game's Bootup.pack they crash the XLink2 loader at boot
# (`exception c0000005` in FUN_7100f4c280). SWMM's own overlay keeps the game's: so do we.
KEEP_GAME_PACK_FILES = frozenset(('ELink2/ELink2DB.sbelnk', 'SLink2/SLink2DB.sbslnk'))
LOOKS_ONLY = False  # (2026-11-30, --looks-only: the mods contribute only character-look files (no UI/Event/Voice))
LOOK_RSTB_KB = 2048  # (2026-11-30) room beside a look model's file, for the loader's node heap (patch_look_rstb)
LOOK_PROFILES = []   # (2026-12-01, --look NAME=DIR) one per character look: its own LOOK/PACK_LOOKS/animation
LINK_DIR = LOOK_DIR     # (link_mods) the look folder it writes, e.g. coop_look2
LINK_M_PREFIX = 'CoopM_'  # (link_mods) that look's model copy prefix
LINK_LNK_M = 'LnkM'       # (link_mods) that look's Link copy name
LINK_K = 1                # (link_mods) that look's index
LINK_LIST = MOD_LIST      # (link_mods) the list of files it linked/overwrote
LOOK_DIR_NAMES = {1: 'coop_look'}  # look index -> its folder in the overlay (coop_look, coop_look2, ...)
VOICE_KEYS = {}  # (2026-12-01) Voice AS name (VoiceJump) -> the SLink key it fires (PV405), from the player .bas
ANIM_SETS = None  # (2026-12-01, za2) the look being built keeps its own extra animation sets (look_clips.find_anim_sets)
ANIM_SETS_ALL = []  # every look's sets (patch_look_rstb gives their files the room they need)
MOD_BANK = False  # (2026-12-01) the look being read changes Sound/Resource/PlayerVoice.bars (it has a voice bank)
LOOK_BANK = False  # (2026-12-01) set_look_globals: the look being built has its own voice bank (drop its Voice AS)


def look_dir_name(k):
    return 'coop_look' if k <= 1 else f'coop_look{k}'


def look_tag(k):  # (2026-12-01) look 1 = M, look 2 = A, look 3 = B ... (letters: a digit in a resource name made the game reject the figure)
    return 'M' if k <= 1 else chr(ord('A') + k - 2)


def look_m_prefix(k):  # model folder prefix for that look's copies (same length as Armor_001's 6)
    return 'CoopM_' if k <= 1 else f'Coop{look_tag(k)}_'


def look_actor_suffix(k):  # Dm_CoopLinkS -> Dm_CoopLinkS_M / _MA ...
    return '_M' if k <= 1 else f'_M{look_tag(k)}'


def look_list_name(base, k):  # the model list / AS user names of that look's figures
    return base + 'M' if k <= 1 else f'{base}{look_tag(k)}'


def look_of_actor(name):
    """The look index of a figure actor's name (0: none)."""
    m = re.match(r'^Dm_CoopLnk[A-Z]([A-Z])$', name) or re.match(r'^Dm_CoopM([A-Z])_', name)
    if m:
        return ord(m.group(1)) - ord('A') + 2
    return 1 if name.endswith('_M') or name.startswith('Dm_CoopM_') else 0


def set_look_globals(p):
    """Make a look profile (LOOK_PROFILES entry) the one the look helpers work on."""
    global LOOK, PACK_LOOKS, PACK_MODELS, MOD_PLAYER_ANIM, LOOK_BANK, ANIM_SETS, GLIDER
    LOOK = p['look']
    PACK_LOOKS = p['packs']
    PACK_MODELS = p['models']
    MOD_PLAYER_ANIM = p['anim']
    LOOK_BANK = p.get('bank', False)
    ANIM_SETS = p.get('animsets')
    GLIDER = p.get('glider')
    global GP_PATCH, DEEPMERGE, LOOK_SRC_DIRS
    GP_PATCH = p.get('gppatch')
    DEEPMERGE = p.get('deepmerge') or {}
    LOOK_SRC_DIRS = [p['dir']] if p.get('dir') else list(p.get('dirs') or ())


# (2026-12-03, user report: as Linkle, head spins and body sinks in every NPC talk)
# The Linkle mod's GameROMPlayer (in its Pack/TitleBG.pack) is a BNP patch holding ONLY Physics/Cloth/Link/Link.hkcl
# (her hair / skirt cloth). The look's pack copy keeps just the LOOK_PACK_RE entries, so her player ran the GAME's
# Link.hkcl on her model: in every NPC talk her head turned round and her body sank out of view (seen solo too, not
# with the plain SWMM mods). Now a look whose mod changes GameROMPlayer (and has no animation sets, which bring their
# own whole pack) gets the game's GameROMPlayer with the mod's changed files laid over it, in that look's pack only;
# its table entries grow (patch_look_rstb). Off: SAVAGEWIND_COOP_GPPATCH=0.
GP_PATCH = None      # the current look's {'pack', 'gp' (stored bytes), 'gp_size', 'files': {name: (size, game size)}}
GP_PATCHES_ALL = []  # every look's (patch_look_rstb)
DEEPMERGE = {}       # (DEEPMERGE) the current look's BNP parameter patches (look_clips.bnp_deepmerge)
DEEPMERGE_DONE = {}  # every patched inner file: name -> (new size, game size) (patch_look_rstb gives them room)
LOOK_SRC_DIRS = []   # (2026-12-04, issue #30) source romfs dir(s) of the look being built (for look_hair_pack)


def look_gp_patch(layer_dir, name):
    if os.environ.get('SAVAGEWIND_COOP_GPPATCH') == '0':
        return None
    pd = os.path.join(layer_dir, 'Pack')
    if not os.path.isdir(pd):
        return None
    game_tb = oead.Sarc(open(os.path.join(GAME, 'Pack', 'TitleBG.pack'), 'rb').read())
    game_raw = bytes(game_tb.get_file(GP_REL).data)
    game_gp = game_player_pack()
    for f in sorted(os.listdir(pd)):
        if not f.endswith('.pack'):
            continue
        try:
            g = oead.Sarc(open(os.path.join(pd, f), 'rb').read()).get_file(GP_REL)
            if g is None:
                continue
            mod_gp = oead.Sarc(unyaz(g.data))
        except Exception:  # (#69: oead.InvalidDataError too)
            continue
        w = oead.SarcWriter.from_sarc(game_gp)
        files = {}
        # (2026-12-09, GPNOSETS) this patch is only used when the look's animation sets were not kept (find_anim_sets
        # returned None: a set nobody serves). Then the mod's AS list and AS files must not come along either: an AS
        # list naming a missing set kept the game on the loading screen for ever (user, Linkle with Custom_Girly_*).
        # Off: SAVAGEWIND_COOP_GPNOSETS=0.
        no_as = False
        if os.environ.get('SAVAGEWIND_COOP_GPNOSETS') != '0':
            try:
                game_sets = set(_addres_anims(game_gp)[1])
                no_as = any(a not in game_sets for a in _addres_anims(mod_gp)[1])
            except Exception:  # (an AS list oead can't read: leave the AS files out too)
                no_as = mod_gp.get_file('Actor/ASList/Player.baslist') is not None
        dropped = []
        for mf in mod_gp.get_files():
            gf = game_gp.get_file(mf.name)
            md = bytes(mf.data)
            if gf is not None and unyaz(gf.data) == unyaz(md):
                continue
            if no_as and (mf.name.startswith('Actor/AS/') or mf.name.startswith('Actor/ASList/')):
                dropped.append(mf.name)
                continue
            w.files[mf.name] = md
            files[mf.name] = (len(unyaz(md)), len(unyaz(gf.data)) if gf is not None else 0)
        if dropped:
            print(f'look {name}: {len(dropped)} AS file(s) of its GameROMPlayer left out (its animation sets were not '
                  f'kept): {", ".join(sorted(dropped))}')
        if not files:
            return None
        merged = bytes(w.write()[1])
        stored = bytes(oead.yaz0.compress(merged)) if game_raw[:4] == b'Yaz0' else merged
        print(f'look {name}: its GameROMPlayer changes {", ".join(sorted(files))}: laid over the game\'s for this look')
        return {'pack': 'Pack/' + f, 'gp': stored, 'gp_size': len(merged), 'files': files}
    return None


def open_new(path, mode='wb'):
    """(HARDLINK, 2026-12-15) Open a file for writing as a NEW file when it is a hard link. link_mods links the mods'
    files (SWMM's merged overlay) into the overlay; a later write with open(dst, 'wb') went THROUGH the link and
    changed SWMM's own file (its ResourceSizeTable got the co-op's table, and every other overlay linked to it too)."""
    try:
        if os.stat(path).st_nlink > 1:
            os.remove(path)
    except OSError:
        pass
    return open(path, mode)


def unyaz(b):
    b = bytes(b)
    return bytes(oead.yaz0.decompress(b)) if b[:4] == b'Yaz0' else b


# (#78, 2026-12-06) SWMM keeps an installed mod in UKMM's package format: each file Zstandard-compressed with UKMM's
# dictionary (crates/uk-mod/data/zsdic, built into swmm.exe) and holding a CBOR-encoded resource: {"Binary": bytes}
# for a model, structured data (Mergeable / Sarc) for actor packs, physics, ... When only that copy is left (no original
# package in SWMM's tmp), a character mod's models are turned back into the game's Model/*.sbfres here; its other files
# are dropped, as any character look's non-look files are. The dictionary is read from the player's own swmm.exe (found
# by its header and checked by its hash), not shipped.
ZSTD_MAGIC = b'\x28\xb5\x2f\xfd'
UKMM_DICT_HEAD = b'\x37\xa4\x30\xec' + (2036287325).to_bytes(4, 'little')
UKMM_DICT_LEN = 112640
UKMM_DICT_SHA256 = 'e0410c5721898d834aa172c82b850285b9d08a25134d29356be80e91c75d85fe'
_ukmm_dict = None


def swmm_exe_candidates():
    env = os.environ.get('SAVAGEWIND_SWMM_EXE')
    if env:
        yield env
    for base in (os.environ.get('ProgramW6432'), os.environ.get('ProgramFiles'), os.environ.get('ProgramFiles(x86)')):
        if base:
            yield os.path.join(base, 'SWMM', 'swmm.exe')
    if os.environ.get('LOCALAPPDATA'):
        yield os.path.join(os.environ['LOCALAPPDATA'], 'Programs', 'SWMM', 'swmm.exe')
    import shutil
    for n in ('swmm', 'swmm.exe', 'SWMM'):
        p = shutil.which(n)
        if p:
            yield p
    home = os.path.expanduser('~')
    for rel in ('.local/bin/swmm', '.local/share/swmm/swmm', 'Applications/swmm'):
        yield os.path.join(home, rel)


def ukmm_dict():
    """UKMM's Zstandard dictionary from the player's SWMM program, or None."""
    global _ukmm_dict
    if _ukmm_dict is not None:
        return _ukmm_dict or None
    import hashlib
    _ukmm_dict = b''
    for exe in swmm_exe_candidates():
        try:
            if not os.path.isfile(exe) or os.path.getsize(exe) > 512 << 20:
                continue
            data = open(exe, 'rb').read()
        except OSError:
            continue
        i = data.find(UKMM_DICT_HEAD)
        while i >= 0:
            d = data[i:i + UKMM_DICT_LEN]
            if hashlib.sha256(d).hexdigest() == UKMM_DICT_SHA256:
                _ukmm_dict = d
                print(f'mods: SWMM package dictionary read from {exe}')
                return d
            i = data.find(UKMM_DICT_HEAD, i + 1)
    print('mods: WARNING: SWMM program (swmm.exe) not found: its converted mod files can not be read '
          '(set SAVAGEWIND_SWMM_EXE to its path)')
    return None


_CBOR_PAIR = re.compile(rb'\x18(.)', re.S)


def ukmm_binary(raw):
    """The bytes of a UKMM {"Binary": [u8...]} resource (CBOR), or None for any other kind."""
    if raw[:8] != b'\xa1fBinary':
        return None
    head, p = raw[8], 9
    major, info = head >> 5, head & 0x1f
    if major == 2:  # (a byte string, if a writer ever used one)
        pass
    elif major != 4:
        return None
    if info < 24:
        n = info
    elif info in (24, 25, 26, 27):
        w = 1 << (info - 24)
        n, p = int.from_bytes(raw[p:p + w], 'big'), p + w
    else:
        return None
    if major == 2:
        out = raw[p:p + n]
    else:
        # an array of small unsigned ints: a value < 24 is its own byte, 24..255 is 0x18 then the value
        out = _CBOR_PAIR.sub(rb'\1', raw[p:])
    return out if len(out) == n else None


def swmm_convert_look_dir(d, option=False):
    """Turn a SWMM-packed character mod (extracted into d) into game files in place: Model/*.bfres (Zstandard + UKMM
    CBOR) -> Model/*.sbfres (Yaz0). Its other SWMM-packed files are removed (a look uses only its look files).
    Returns (models converted, files removed, failed)."""
    if not os.path.isdir(d):
        return 0, 0, 0
    packed = []
    for root, _dirs, files in os.walk(d):
        for f in files:
            p = os.path.join(root, f)
            try:
                with open(p, 'rb') as fh:
                    if fh.read(4) == ZSTD_MAGIC:
                        packed.append(p)
            except OSError:
                pass
    if not packed:
        # (2026-12-08, discussion 15) converted by an earlier build: the launcher's cache keeps the converted folder
        # (stamped), so a later build (a co-op update) found no packed files, forgot the mod's other files and lost
        # the merged-overlay look files and the options' world layers (Shield Fix). Read the list saved then.
        try:
            with open(os.path.join(d, SWMM_PACKED_LIST), encoding='utf-8') as fh:
                lines = fh.read().splitlines()
            SWMM_PACKED_OTHERS[os.path.normcase(os.path.abspath(d))] = (
                {x for x in lines[1:] if x}, int(lines[0]), option)
        except (OSError, ValueError, IndexError):
            pass
        return 0, 0, 0
    zd = ukmm_dict()
    try:
        import zstandard
    except ImportError:
        zstandard = None
        print('mods: WARNING: the zstandard module is missing: SWMM-packed mod files can not be read')
    if not (zd and zstandard):  # (left as they are: a later run with SWMM found converts them)
        return 0, 0, sum(1 for p in packed if re.search(r'[\\/]Model[\\/][^\\/]+\.bfres$', p))
    dec = zstandard.ZstdDecompressor(dict_data=zstandard.ZstdCompressionDict(zd, dict_type=zstandard.DICT_TYPE_FULLDICT))
    conv = removed = failed = 0
    others = set()  # (its other packed files: what SWMM's merged overlay may hold converted, _swmm_look_from_merged)
    for p in packed:
        rel = os.path.relpath(p, d).replace('\\', '/')
        model = re.search(r'(^|/)Model/[^/]+\.bfres$', rel) is not None
        if not model:
            others.add(rel)
        data = None
        # (2026-12-10, VOICEPACKED, #93's family) the look's own voice bank (Sound/Resource/PlayerVoice.bars, a plain
        # UKMM binary like a model) was removed with the other packed files: a look under another character mod (Zelda's
        # Ballad under Linkle) got no voice from SWMM's merged overlay either (TOPONLY) and spoke with Link's voice.
        # Decoded and kept in place now. SAVAGEWIND_COOP_VOICEPACKED=0: off.
        if rel in LOOK_SOUNDS and os.environ.get('SAVAGEWIND_COOP_VOICEPACKED') != '0':
            try:
                vb = ukmm_binary(dec.decompress(open(p, 'rb').read(), max_output_size=256 << 20))
            except Exception as e:
                vb = None
                print(f'mods: WARNING: {rel}: {e}')
            if vb is not None and vb[:4] == b'BARS':
                with open_new(p) as fh:
                    fh.write(vb)
                print(f'mods: its own voice bank ({rel}, {len(vb)} bytes) read from its SWMM package')
                continue
        if model:
            try:
                data = ukmm_binary(dec.decompress(open(p, 'rb').read()))
            except Exception as e:
                print(f'mods: WARNING: {rel}: {e}')
        if data is not None:
            dst = p[:-len('.bfres')] + '.sbfres'
            with open_new(dst) as fh:
                fh.write(bytes(oead.yaz0.compress(data)))
            conv += 1
        elif model:
            failed += 1
        os.remove(p)
        if data is None:
            removed += 1
    # UKMM splits a pack into its files: Linkle's body (Model/Link), underwear and paraglider came out as loose models,
    # but the game (and the look builder) read them from Pack/TitleBG.pack. Put them back into a copy of the game's
    # pack, as the mod's original package has it (seen 2026-12-06: loose only, the player stayed Link).
    tb_game = os.path.join(GAME, 'Pack', 'TitleBG.pack')
    tb_mod = os.path.join(d, 'Pack', 'TitleBG.pack')
    # (not for a SWMM option: laid over the look, a whole copy of the game's pack put the game's Link back; an option
    # keeps its models loose, which the look builder reads too)
    if conv and not option and os.path.isfile(tb_game) and not os.path.isfile(tb_mod):
        gs = oead.Sarc(open(tb_game, 'rb').read())
        inside = {f.name for f in gs.get_files()}
        moved = []
        for root, _dirs, files in os.walk(os.path.join(d, 'Model')):
            for f in files:
                rel = 'Model/' + os.path.relpath(os.path.join(root, f), os.path.join(d, 'Model')).replace('\\', '/')
                if rel in inside:
                    moved.append((rel, os.path.join(root, f)))
        # (VOICEPACKED) its decoded voice bank too: the game reads the player's voice from Pack/TitleBG.pack (the loose
        # copy stays: the partner's voice player reads it)
        kept = []
        for rel in LOOK_SOUNDS:
            vp = os.path.join(d, *rel.split('/'))
            if moved and rel in inside and os.path.isfile(vp) and os.environ.get('SAVAGEWIND_COOP_VOICEPACKED') != '0':
                kept.append((rel, vp))
        if moved:
            w = oead.SarcWriter.from_sarc(gs)
            for rel, p in kept:
                w.files[rel] = open(p, 'rb').read()
            for rel, p in moved:
                w.files[rel] = open(p, 'rb').read()
                os.remove(p)
            os.makedirs(os.path.dirname(tb_mod), exist_ok=True)
            _align, blob = w.write()
            with open_new(tb_mod) as fh:
                fh.write(bytes(blob))
            print(f'mods: {len(moved)} model(s) put back into its Pack/TitleBG.pack: '
                  + ', '.join(r.split('/')[-1] for r, _p in moved[:6]) + (' ...' if len(moved) > 6 else ''))
    SWMM_PACKED_OTHERS[os.path.normcase(os.path.abspath(d))] = (others, conv, option)
    try:  # (for a later build of the same converted folder, above)
        with open(os.path.join(d, SWMM_PACKED_LIST), 'w', encoding='utf-8', newline='\n') as fh:
            fh.write('\n'.join([str(conv)] + sorted(others)) + '\n')
    except OSError:
        pass
    # (its other files are taken from SWMM's merged overlay by swmm_looks_from_merged, once its options are read too)
    return conv, removed - failed, failed


# (2026-12-08, OPTMERGED, discussion 15 on 0.5.7: Zelda's Ballad's Shield Fix and animations did nothing) Per SWMM-packed
# look / option folder: (its non-model packed files, models converted, is an option). A packed option kept only its
# models: its other files (Shield Fix: 33 Weapon_Shield packs; an animation option: AS files in GameROMPlayer) were
# deleted, and OPTWORLD reads only BNP logs. SWMM's merged overlay holds them converted, with the ticked options applied.
SWMM_PACKED_OTHERS = {}
SWMM_PACKED_LIST = '.coop_swmm_packed.txt'  # (in a converted folder: its models count, then its other packed files)
MERGED_WORLD_FILES = []  # (world-layer files copied from the merged overlay: their table entries come from SWMM's too)


def swmm_looks_from_merged(look_specs, look_opts):
    """Each SWMM-packed look takes its other look files from SWMM's merged overlay (_swmm_look_from_merged), with the
    look files its packed options change added (they are merged into the same files). Returns how many were taken."""
    if not SWMM_MERGED:
        return 0
    n = 0
    for i, (name, d, _s) in enumerate(look_specs):
        others, conv, _opt = SWMM_PACKED_OTHERS.get(os.path.normcase(os.path.abspath(d)), (set(), 0, False))
        if not conv:
            continue
        # (2026-12-08 TOPONLY) the merged copy of a file is the top character mod's: in a profile with Linkle above two
        # Zelda's Ballad mods, every look took Linkle's GameROMPlayer and voice (the launcher already said "under
        # another character mod: not taken"). Only the first (top) look takes files from it. SAVAGEWIND_COOP_TOPONLY=0: off.
        if i > 0 and os.environ.get('SAVAGEWIND_COOP_TOPONLY') != '0':
            print(f'mods: look {name}: under another character mod: its other look files are not taken from SWMM\'s '
                  f'merged overlay (they are the top mod\'s there)')
            continue
        want = set(others)
        if os.environ.get('SAVAGEWIND_COOP_OPTMERGED') != '0':
            for od in look_opts.get(name, []):
                o_others = SWMM_PACKED_OTHERS.get(os.path.normcase(os.path.abspath(od)), (set(),))[0]
                want |= {r for r in o_others if not _option_world_pack(r)}
        if want:  # (#96: icons only for the top look: the merged copy of an icon is the top character mod's)
            n += _swmm_look_from_merged(d, want, SWMM_MERGED, icons=i == 0)
    return n


# (2026-12-08, GitHub #96: "with Linkle I only get the player models") A character mod's item icons (Zelda's Ballad: 784
# armor icons with her wearing them) are left out by the look-only rule. The icons of what the player wears (armor,
# paraglider, worn items) are look files now: served only to that look's player (coop_look*/UI/StockItem/). An option's
# other icons (Linkle's Royal Weapons: its 5 weapons) belong with its world actor packs, for everyone.
# SAVAGEWIND_COOP_LOOKICONS=0: off.
LOOK_ICON_RE = re.compile(r'^UI/StockItem/(Armor_|PlayerStole|Obj_Head_)[^/]*\.s?bitemico$')


def look_icons_enabled():
    return os.environ.get('SAVAGEWIND_COOP_LOOKICONS') != '0'


def _option_world_rel(r):
    """An option's world actor pack, by its packed name (UKMM drops the Yaz0 's': Actor/Pack/X.bactorpack): the game's
    name (Actor/Pack/X.sbactorpack), or None for anything else (look actors included). (#96) Also an option's icon of
    something the player doesn't wear (UI/StockItem/X.sbitemico)."""
    if (r.startswith('UI/StockItem/') and r.endswith(('.bitemico', '.sbitemico')) and look_icons_enabled()
            and not LOOK_ICON_RE.match(r)):
        return r if r.endswith('.sbitemico') else r[:-len('.bitemico')] + '.sbitemico'
    if not r.startswith('Actor/Pack/') or not r.endswith(('.bactorpack', '.sbactorpack')):
        return None
    g = r if r.endswith('.sbactorpack') else r[:-len('.bactorpack')] + '.sbactorpack'
    return None if _LOOK_ACTOR_RE.match(g) else g


def _option_world_pack(r):
    """(2026-12-08, discussion 15, seen in SWMM+ 0.2.6's Zelda's Ballad.zip) _option_world_rel, or for an option's packed
    inner file (SWMM+ keeps 'options/Shield Fix/Actor/GeneralParamList/Weapon_Shield_001.bgparamlist', not the pack) the
    world actor pack named after it, when SWMM's merged overlay has that pack (SWMM changed it). None otherwise."""
    g = _option_world_rel(r)
    if g or not SWMM_MERGED or not r.startswith('Actor/') or r.startswith('Actor/Pack/'):
        return g
    stem = os.path.splitext(os.path.basename(r))[0]
    g = 'Actor/Pack/' + stem + '.sbactorpack'
    if _LOOK_ACTOR_RE.match(g) or not os.path.isfile(os.path.join(SWMM_MERGED, 'Actor', 'Pack', stem + '.sbactorpack')):
        return None
    return g


# (2026-12-08, GitHub discussion 15: Zelda's Ballad's animations and voice gone after 0.5.5) A SWMM-packed character
# mod kept only its models: its other look files (the voice bank and the GameROMPlayer pack with its animation lists,
# both inside Pack/TitleBG.pack, and its armor actor packs) are UKMM data we can't turn back into game files. 0.5.4 only
# got them by luck, when another packed mod made the whole merged overlay a world layer. SWMM's merged overlay (--swmm-merged)
# holds them converted: those the mod itself has are taken from there. With several character mods the merged copy
# is the top one's (logged). SAVAGEWIND_COOP_PACKEDLOOKFILES=0: off. Returns how many files were taken.
SWMM_MERGED = None
# (2026-12-08, discussion 15 crash: 0xC0000409, c0000005 write at 0 in FUN_71015795e8 while Zelda's Ballad's
# Armor_Default packs loaded) Files taken from SWMM's merged overlay can hold files the game's own packs don't have or
# have smaller (her cloth), so our table kept too small an entry. SWMM's merged table sized them all: patch_look_rstb
# takes its entry for every file of the look folders (the larger wins). SAVAGEWIND_COOP_MERGEDRSTB=0: off.
MERGED_RSTB_SRC = None


def _swmm_look_from_merged(d, others, merged, icons=True):
    if os.environ.get('SAVAGEWIND_COOP_PACKEDLOOKFILES') == '0' or not os.path.isdir(merged):
        return 0
    import shutil
    want = set()
    for r in others:  # (UKMM drops the Yaz0 's' of an extension: Actor/Pack/X.bactorpack is the game's X.sbactorpack)
        want.add(r)
        m = re.match(r'^(.*\.)([^./]+)$', r)
        if m and not m.group(2).startswith('s'):
            want.add(m.group(1) + 's' + m.group(2))
    loose = []
    for r in sorted(want):
        if not (r.startswith(('Actor/Pack/Armor_', 'Physics/Cloth/Armor_')) or r == 'Sound/Resource/PlayerVoice.bars'
                or (icons and look_icons_enabled() and LOOK_ICON_RE.match(r) and r.endswith('.sbitemico'))):
            continue
        src, dst = os.path.join(merged, *r.split('/')), os.path.join(d, *r.split('/'))
        if os.path.isfile(src) and not os.path.isfile(dst):
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copyfile(src, dst)
            loose.append(r)
    inner = []
    mtb, tb_mod = os.path.join(merged, 'Pack', 'TitleBG.pack'), os.path.join(d, 'Pack', 'TitleBG.pack')
    tb_game = os.path.join(GAME, 'Pack', 'TitleBG.pack')
    if os.path.isfile(mtb) and os.path.isfile(tb_game):
        try:
            ms = oead.Sarc(open(mtb, 'rb').read())
            base = oead.Sarc(open(tb_mod if os.path.isfile(tb_mod) else tb_game, 'rb').read())
            w = oead.SarcWriter.from_sarc(base)
            for f in base.get_files():
                n = f.name
                hit = n in want
                if not hit and n.endswith('.sbactorpack'):  # (the mod changes a file inside it: GameROMPlayer's AS)
                    try:
                        sub = oead.Sarc(oead.yaz0.decompress(bytes(f.data)))
                        hit = any(x.name in want for x in sub.get_files())
                    except Exception:
                        pass
                mf = ms.get_file(n) if hit else None
                if mf is not None:
                    w.files[n] = bytes(mf.data)
                    inner.append(n)
            if inner:
                os.makedirs(os.path.dirname(tb_mod), exist_ok=True)
                _align, blob = w.write()
                with open_new(tb_mod) as fh:
                    fh.write(bytes(blob))
        except Exception as e:
            print(f'mods: WARNING: SWMM merged Pack/TitleBG.pack: {e}')
    if loose or inner:
        global MERGED_RSTB_SRC
        MERGED_RSTB_SRC = merged
        print(f'mods: {len(loose) + len(inner)} of its other look file(s) taken from SWMM\'s merged overlay, where SWMM '
              f'converted them (' + ', '.join(r.split('/')[-1] for r in (inner + loose)[:6])
              + (' ...' if len(loose) + len(inner) > 6 else '') + '; with several character mods: the top one\'s)')
    return len(loose) + len(inner)


# (2026-12-03 PATCHPACK, user report: Linkle lost her hair after a load, fixed by changing the tunic and back) The
# Linkle mod's armor actor packs are BNP-style PATCHES: Armor_001_Head_B (the Hylian hood worn with the Rito top) holds
# only its cloth file - no ActorLink, model list or params - so the game could not create it and her head was bare
# (no hood, and no hair since the head slot was taken). 129 of its armor packs are like that. Each look actor pack the
# game also has is now laid over the game's own pack (the mod's entries win). SAVAGEWIND_COOP_PATCHPACK=0 (when
# building): copied as they are, as before.
PATCHPACK = os.environ.get('SAVAGEWIND_COOP_PATCHPACK', '1') != '0'


def _patch_actorpack(src, rel):
    """The game's actor pack of the same name with the look pack's entries laid over it, or None (no game pack, the
    look's pack already has every entry, or not a pack)."""
    game_path = os.path.join(GAME, 'Actor', 'Pack', rel.rsplit('/', 1)[-1])
    if not os.path.isfile(game_path):
        return None
    try:
        raw = bytes(src) if isinstance(src, (bytes, bytearray)) else open(src, 'rb').read()
        game_raw = open(game_path, 'rb').read()
        mod_names = {f.name for f in oead.Sarc(unyaz(raw)).get_files()}
        if not {f.name for f in oead.Sarc(unyaz(game_raw)).get_files()} - mod_names:
            return None
        return _merge_sarc(game_raw, raw)
    except Exception as e:
        print(f'warning: {rel}: not merged with the game\'s pack ({e})')
        return None


def _merge_sarc(base_raw, opt_raw):
    """(SWMM options) a BNP option's pack is a PATCH holding only the entries it changes: lay its entries over the base
    mod's pack (option wins; an entry that is a SARC in both is merged the same way). Keeps the base's yaz0 state."""
    comp = bytes(base_raw[:4]) == b'Yaz0'
    base, opt = oead.Sarc(unyaz(base_raw)), oead.Sarc(unyaz(opt_raw))
    w = oead.SarcWriter.from_sarc(base)
    have = {f.name: bytes(f.data) for f in base.get_files()}
    for f in opt.get_files():
        data = bytes(f.data)
        old = have.get(f.name)
        if old is not None and unyaz(old)[:4] == b'SARC' and unyaz(data)[:4] == b'SARC':
            data = _merge_sarc(old, data)
        w.files[f.name] = data
    out = bytes(w.write()[1])
    return bytes(oead.yaz0.compress(out)) if comp else out


def _option_gp_deepmerge(name, out, opts):
    """(2026-12-08 OPTANIM, discussion 15: Zelda's Ballad Standalone Port's "Replacement Animations" = her walk / idle)
    An option's BNP patches to the player's animation files (logs/deepmerge.aamp keys Pack/TitleBG.pack//
    Actor/Pack/GameROMPlayer.sbactorpack//Actor/AS/Player_Move.bas, ...ASList/Player.baslist) were never applied: only
    the option's model was used. They are applied to the look's GameROMPlayer (its own, else the game's) inside the
    merged look's Pack/TitleBG.pack; look_gp_patch then lays it over the game's with grown table entries.
    SAVAGEWIND_COOP_OPTANIM=0: off."""
    if os.environ.get('SAVAGEWIND_COOP_OPTANIM') == '0':
        return
    pre = ('Pack/TitleBG.pack', GP_REL)
    dm = {}
    for od in opts:
        for k, v in bnp_deepmerge(od).items():
            if k[:2] == pre and len(k) > 2:
                dm[k] = v
    if not dm:
        return
    tb = os.path.join(out, 'Pack', 'TitleBG.pack')
    if not os.path.isfile(tb):
        print(f'look {name}: WARNING: its options patch the player animations, but the look has no Pack/TitleBG.pack; '
              'not applied')
        return
    try:
        s = oead.Sarc(open(tb, 'rb').read())
        g = s.get_file(GP_REL)
        gp_raw = bytes(g.data) if g is not None else bytes(
            oead.Sarc(open(os.path.join(GAME, 'Pack', 'TitleBG.pack'), 'rb').read()).get_file(GP_REL).data)
        new_gp, done = apply_deepmerge_sarc(gp_raw, dm, pre)
        if new_gp is None:
            print(f'look {name}: WARNING: its options\' animation patches matched no file; not applied')
            return
        w = oead.SarcWriter.from_sarc(s)
        w.files[GP_REL] = new_gp
        blob = bytes(w.write()[1])
        os.remove(tb)  # (a hard link to the look's own file: never rewrite in place)
        with open_new(tb) as fh:
            fh.write(blob)
        print(f'look {name}: its options patch {len(done)} player animation file(s) '
              f'({", ".join(sorted(n.split("/")[-1] for n, _s, _o in done))}): applied to its GameROMPlayer')
    except Exception as e:  # (never lose the look over an option)
        print(f'look {name}: WARNING: its options\' animation patches were not applied ({e})')


def merge_look_options(name, base_dir, opt_dirs):
    """(2026-12-02) SWMM keeps a mod's ticked options (Linkle's Umbrella Glider: a TitleBG.pack patch with a new
    glider + Player_Animation) apart from its main files. Build <cache>/coop-merged/romfs = base dir with each option
    dir laid over it in order (a later option wins; packs merged entry by entry; other files hard-linked). Returns the
    merged dir, or base_dir when there is nothing to merge or the merge fails."""
    import shutil
    opts = [o for o in opt_dirs if os.path.isdir(o)]
    if not opts:
        return base_dir
    try:
        root = os.path.commonpath([os.path.abspath(base_dir)] + [os.path.abspath(o) for o in opts])
        out = os.path.join(root, 'coop-merged', 'romfs')
        if os.path.normcase(os.path.abspath(out)).startswith(os.path.normcase(os.path.abspath(base_dir)) + os.sep):
            return base_dir  # (would write inside the look folder itself)
        # (delete, never rewrite in place: the overlay holds hard links to the last merge's files)
        shutil.rmtree(os.path.dirname(out), ignore_errors=True)
        files = {}  # rel -> list of source paths, base first
        for d in [base_dir] + opts:
            for r, ds, fs in os.walk(d):
                ds[:] = [x for x in ds if not x.startswith('.')]
                for fn in fs:
                    if not fn.startswith('.'):
                        p = os.path.join(r, fn)
                        files.setdefault(os.path.relpath(p, d), []).append(p)
        merged_packs = 0
        for rel, srcs in files.items():
            dst = os.path.join(out, rel)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            last = srcs[-1]
            if len(srcs) > 1 and rel.lower().endswith(('.pack', '.sbactorpack', '.sarc', '.ssarc', '.sbeventpack')):
                data = open(srcs[0], 'rb').read()
                for s in srcs[1:]:
                    nxt = open(s, 'rb').read()
                    data = _merge_sarc(data, nxt) if unyaz(data)[:4] == b'SARC' and unyaz(nxt)[:4] == b'SARC' else nxt
                with open_new(dst) as f:
                    f.write(data)
                merged_packs += 1
                continue
            try:
                os.link(last, dst)
            except OSError:
                shutil.copy2(last, dst)
        print(f'look {name}: {len(opts)} SWMM option(s) laid over its files ({merged_packs} pack(s) merged): '
              + '; '.join(os.path.basename(os.path.dirname(os.path.dirname(o))) for o in opts))
        _option_gp_deepmerge(name, out, opts)
        return out
    except Exception as e:  # (never lose the look over an option: keep the base files)
        print(f'look {name}: WARNING: could not apply its SWMM options ({e}); using its main files only')
        return base_dir


# (2026-12-08, discussion 15: Zelda's Ballad Standalone Port's "Shield Fix" option did nothing in co-op) A character
# mod's SWMM option can change WORLD files, not look files: that Shield Fix is only a logs/deepmerge.aamp patching
# the GeneralParamList of 33 Weapon_Shield actor packs. A look keeps only its look files, so it was lost (0.5.4 got it
# by luck from SWMM's merged overlay). Each ticked option's actor packs that are not look packs (its own files and its
# deepmerge targets, patched over the option's / the mod's / the game's pack) become a world layer of their own.
# SAVAGEWIND_COOP_OPTWORLD=0: off.
_LOOK_ACTOR_RE = re.compile(r'^Actor/Pack/(Armor_|Player|GameROMPlayer|Link|Obj_DLC_HeroSoul|Item_Chilled)')


# (2026-12-08, discussion 15: Zelda's Ballad Standalone Port + "Replacement Animations" stuck loading, no crash) The
# option's animation lists use a NEW model file, Model/Zelda_CameraPoses.sbfres (her camera poses), which the game does
# not have. A look takes only its look models, so it was left out and the world never loaded (the player's animation
# resources wait for it). An option's models the game has no file of are now laid over the world as is, each with a
# table entry (its size + LOOK_RSTB_KB). SAVAGEWIND_COOP_OPTMODELS=0: off.
OPTION_NEW_MODELS = {}  # RSTB name (Model/X.bfres) -> entry


def look_option_new_models(name, opt_dirs, seen_dirs):
    if os.environ.get('SAVAGEWIND_COOP_OPTMODELS') == '0':
        return 0
    import shutil
    added = 0
    # (#119) models the game keeps inside TitleBG.pack (the paraglider Item_Parastole2) are not new either: a look's
    # copy of them goes into the look's own pack (LOOKGLIDERPACK), not into the world
    try:
        packed = {f.name for f in oead.Sarc(open(os.path.join(GAME, 'Pack', 'TitleBG.pack'), 'rb').read()).get_files()
                  if f.name.startswith('Model/')}
    except Exception:
        packed = set()
    for od in opt_dirs:
        try:
            rels = sorted(r for r in tree_rels(od) if r.startswith('Model/') and r.endswith('.sbfres')
                          and not os.path.isfile(os.path.join(GAME, *r.split('/'))) and r not in packed)
            if not rels:
                continue
            opt_root = os.path.dirname(os.path.dirname(os.path.abspath(od)))
            out = os.path.join(opt_root, 'coop-models')
            shutil.rmtree(out, ignore_errors=True)
            for r in rels:
                src = os.path.join(od, *r.split('/'))
                dst = os.path.join(out, *r.split('/'))
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copyfile(src, dst)
                OPTION_NEW_MODELS[r[:-len('.sbfres')] + '.bfres'] = (len(unyaz(open(src, 'rb').read()))
                                                                     + LOOK_RSTB_KB * 1024)
            seen_dirs.add(os.path.normcase(os.path.abspath(out)))
            MOD_LAYERS.append((out, False, f'Option:{name}:{os.path.basename(opt_root)}:models'))
            print(f'look {name}: option "{os.path.basename(opt_root)}" adds {len(rels)} new model(s) '
                  f'({", ".join(r.split("/")[-1] for r in rels[:4])}): applied as a world layer')
            added += 1
        except Exception as e:  # (never lose the build over an option)
            print(f'look {name}: WARNING: option {od}: its new models were not applied ({e})')
    return added


def look_option_world_layers(name, base_dir, opt_dirs, seen_dirs):
    global MERGED_RSTB_SRC
    if os.environ.get('SAVAGEWIND_COOP_OPTWORLD') == '0':
        return 0
    import shutil
    added = 0
    for od in opt_dirs:
        try:
            dm = bnp_deepmerge(od)
            rels = set()
            if os.path.isdir(od):
                for r in tree_rels(od):
                    r = r.replace('\\', '/')
                    if r.startswith('Actor/Pack/') and r.endswith('.sbactorpack') and not _LOOK_ACTOR_RE.match(r):
                        rels.add(r)
            for k in dm:
                if k[0].startswith('Actor/Pack/') and k[0].endswith('.sbactorpack') and not _LOOK_ACTOR_RE.match(k[0]):
                    rels.add(k[0])
            # (OPTMERGED) a SWMM-packed option: its world actor packs as SWMM converted them (merged overlay, with the
            # ticked options applied); its own packed copies were deleted (UKMM data)
            merged_src = {}
            if SWMM_MERGED and os.environ.get('SAVAGEWIND_COOP_OPTMERGED') != '0':
                for r in SWMM_PACKED_OTHERS.get(os.path.normcase(os.path.abspath(od)), (set(),))[0]:
                    g = _option_world_pack(r)
                    p = os.path.join(SWMM_MERGED, *g.split('/')) if g else None
                    if p and os.path.isfile(p):
                        merged_src[g] = p
                        rels.add(g)
            if not rels:
                continue
            opt_root = os.path.dirname(os.path.dirname(os.path.abspath(od)))  # (<cache>/<mod>/options/<option>)
            out = os.path.join(opt_root, 'coop-world')
            shutil.rmtree(out, ignore_errors=True)
            n = 0
            for r in sorted(rels):
                src = merged_src.get(r) or next((p for p in (os.path.join(od, *r.split('/')), os.path.join(base_dir, *r.split('/')),
                                        os.path.join(GAME, *r.split('/'))) if os.path.isfile(p)), None)
                if r in merged_src:
                    MERGED_RSTB_SRC = SWMM_MERGED
                    MERGED_WORLD_FILES.append((r, os.path.join(out, *r.split('/'))))
                if src is None:
                    continue
                raw = open(src, 'rb').read()
                if any(k[0] == r for k in dm):
                    m2, done = apply_deepmerge_sarc(raw, dm, (r,))
                    if m2 is not None:
                        raw = m2
                        for nm, size, old in done:
                            prev = DEEPMERGE_DONE.get(nm)
                            DEEPMERGE_DONE[nm] = (max(size, prev[0]) if prev else size, old)
                dst = os.path.join(out, *r.split('/'))
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                with open_new(dst) as fh:
                    fh.write(raw)
                n += 1
            if n:
                seen_dirs.add(os.path.normcase(os.path.abspath(out)))
                MOD_LAYERS.append((out, False, f'Option:{name}:{os.path.basename(opt_root)}'))
                print(f'look {name}: option "{os.path.basename(opt_root)}" changes {n} world actor pack(s) '
                      f'({len(dm)} parameter patch(es)); applied as a world layer (e.g. {sorted(rels)[0]})')
                added += 1
        except Exception as e:  # (never lose the build over an option)
            print(f'look {name}: WARNING: option {od}: its world files were not applied ({e})')
    return added


_BAD_PACKS = set()
def pack_file_ok(path):
    """(#69, 2026-12-06) a mod's .pack must be a SARC (plain or Yaz0). SWMM 0.2.6 slim zips can hold tiny Zstandard
    stubs under .pack names (the HD Texture Pack: 21-byte Pack/TitleBG.pack and Dungeon056.pack); those are skipped
    (the game's or a lower mod's pack is used) with a warning naming the file, instead of failing the whole build."""
    try:
        with open(path, 'rb') as f:
            head = f.read(4)
    except OSError:
        return False
    if head in (b'SARC', b'Yaz0'):
        return True
    if path not in _BAD_PACKS:
        _BAD_PACKS.add(path)
        kind = 'a Zstandard-compressed file' if head == bytes((0x28, 0xb5, 0x2f, 0xfd)) else 'not a SARC archive'
        print(f'mods: WARNING: skipped {path}: {kind}, not a usable .pack (the game\'s own or a lower mod\'s is used)')
    return False


def mod_pack_looks(layers, found):
    global MOD_PLAYER_ANIM
    packs = {}  # filename -> highest-priority mod path
    for layer_dir, _skip_top, _label in layers:
        d = os.path.join(layer_dir, 'Pack')
        if not os.path.isdir(d):
            continue
        for f in sorted(os.listdir(d)):
            if f.endswith('.pack') and f not in packs:
                p = os.path.join(d, f)
                if os.path.isfile(p) and pack_file_ok(p):
                    packs[f] = p
    for f, mod_path in sorted(packs.items()):
        game = os.path.join(GAME, 'Pack', f)
        if not os.path.isfile(game):
            continue
        try:
            ms = oead.Sarc(open(mod_path, 'rb').read())
            names = [x.name for x in ms.get_files() if LOOK_PACK_RE.match(x.name)]
            gs = oead.Sarc(open(game, 'rb').read()) if names else None
        except Exception as e:  # (oead.InvalidDataError is not a RuntimeError)
            print(f'mods: WARNING: {mod_path}: not read as a pack ({e})')
            continue
        changed = {}
        for n in names:
            g = gs.get_file(n)
            if g is None:
                continue
            mb, gb = bytes(ms.get_file(n).data), bytes(g.data)
            m = LOOK_RE.match(n)
            if m:
                PACK_MODELS[n[6:]] = (mb, gb)
            if unyaz(mb) != unyaz(gb):
                changed[n] = gb
                if m:
                    found.add(m.group(1))
                elif n == 'Model/Player_Animation.sbfres':
                    MOD_PLAYER_ANIM = (mb, gb)
                    found.update(('Link', 'Armor_Default'))
                elif n in ('Model/Player_Animation_NoFace.sbfres', 'Actor/Pack/GameROMPlayer.sbactorpack'):
                    found.update(('Link', 'Armor_Default'))
                elif n == 'Actor/Pack/Armor_Default_Head.sbactorpack':
                    found.add('Armor_Default')
        if changed:
            PACK_LOOKS['Pack/' + f] = changed
            if 'Sound/Resource/PlayerVoice.bars' in changed:
                global MOD_BANK
                MOD_BANK = True


_GAME_PLAYER_PACK = []


def game_player_pack():
    """The game's own GameROMPlayer actor pack (oead.Sarc, from its TitleBG.pack), read once."""
    if not _GAME_PLAYER_PACK:
        tb = oead.Sarc(open(os.path.join(GAME, 'Pack', 'TitleBG.pack'), 'rb').read())
        _GAME_PLAYER_PACK.append(oead.Sarc(unyaz(tb.get_file('Actor/Pack/GameROMPlayer.sbactorpack').data)))
    return _GAME_PLAYER_PACK[0]


def _vanilla_player_anim():
    p = os.path.join(GAME, 'Model', 'Player_Animation.sbfres')
    if os.path.isfile(p):
        return open(p, 'rb').read()
    tb = os.path.join(GAME, 'Pack', 'TitleBG.pack')
    if os.path.isfile(tb):
        f = oead.Sarc(open(tb, 'rb').read()).get_file('Model/Player_Animation.sbfres')
        if f is not None:
            return bytes(f.data)
    return None


def mod_looks(layers):
    """The model folders the mods replace for Link's body / armor (both the model and the texture file count)."""
    global MOD_PLAYER_ANIM
    found = set()
    PACK_LOOKS.clear()
    PACK_MODELS.clear()
    MOD_PLAYER_ANIM = None
    global MOD_BANK
    MOD_BANK = False
    mod_pack_looks(layers, found)
    loose_anim_seen = False
    for layer_dir, _skip_top, _label in layers:
        d = os.path.join(layer_dir, 'Model')
        if os.path.isdir(d):
            for f in os.listdir(d):
                m = LOOK_RE.match('Model/' + f)
                # (0.7.0 Mods tab) a loose mod file is a look even when the game keeps that model inside a pack
                # (Model/Link.sbfres is in Pack/TitleBG.pack, so it has no loose game file to compare with)
                if m:
                    found.add(m.group(1))
            if not loose_anim_seen:
                ap = os.path.join(d, 'Player_Animation.sbfres')
                if os.path.isfile(ap):
                    loose_anim_seen = True
                    gb = _vanilla_player_anim()
                    mb = open(ap, 'rb').read()
                    if gb is not None and unyaz(mb) != unyaz(gb):
                        MOD_PLAYER_ANIM = (mb, gb)
                        found.update(('Link', 'Armor_Default'))
            if os.path.isfile(os.path.join(d, 'Player_Animation_NoFace.sbfres')):
                found.update(('Link', 'Armor_Default'))
        if os.path.isfile(os.path.join(layer_dir, 'Actor', 'Pack', 'GameROMPlayer.sbactorpack')):
            found.update(('Link', 'Armor_Default'))
        if (os.path.isfile(os.path.join(layer_dir, 'Actor', 'Pack', 'Armor_Default_Head.sbactorpack')) or
                os.path.isdir(os.path.join(layer_dir, 'Physics', 'Cloth', 'Armor_Default'))):
            found.add('Armor_Default')
    if os.environ.get('SAVAGEWIND_COOP_LOOKANIM') == '0':  # (2026-11-30) bisect switch: no per-look player animation
        MOD_PLAYER_ANIM = None
    return found


def look_folder(folder, prefix):
    """A look folder's copy name, the same length: Armor_001 -> CoopV_001 / CoopM_001 / Coop2_001, Link -> LnkV /
    LnkM / Lnk2 ('' for another name)."""
    if folder.startswith('Armor_'):
        return prefix + folder[6:]
    if folder == GLIDER_FOLDER and prefix.startswith('Coop') and prefix.endswith('_') and len(prefix) == 6:
        return 'Item_Parastole' + prefix[4]  # (hairglider: CoopV_ -> Item_ParastoleV, CoopA_ -> Item_ParastoleA)
    if folder == 'Link':
        if prefix == 'CoopV_':
            return 'LnkV'
        if prefix == 'CoopM_':
            return 'LnkM'
        if prefix.startswith('Coop') and prefix.endswith('_') and len(prefix[4:-1]) == 1 and prefix[4:-1].isalpha():
            return 'Lnk' + prefix[4:-1]
    return ''


def look_model(model, prefix):
    """The model reference(s) of a variant with the look folders renamed (prefix CoopV_ / CoopM_)."""
    if isinstance(model, tuple):
        # (a unit named like its file, Link/Link: the bfres keeps the two names in one pooled string, so look_copy
        # renamed the unit too: LnkV/LnkV. 2026-11-28 test_look.sh: unit Link in LnkV, the avatar spawn failed)
        if model[0] in LOOK:
            f = look_folder(model[0], prefix)
            return (f, f if model[1] == model[0] else model[1])
        return model
    if isinstance(model, list):
        return [look_model(m, prefix) for m in model]
    return model


def uses_look(model):
    if isinstance(model, tuple):
        return model[0] in LOOK
    if isinstance(model, list):
        return any(uses_look(m) for m in model)
    return False


def unlink_mods(out):
    """Remove the mod files an earlier run linked in (a mod turned off must not stay)."""
    import glob
    n = 0
    for lst in sorted(glob.glob(os.path.join(out, 'coop_mod_files*.txt'))):
        for rel in open(lst, encoding='utf-8').read().splitlines():
            path = os.path.normpath(os.path.join(out, rel))
            if rel and not os.path.isabs(rel) and '..' not in rel.split('/') and os.path.isfile(path):
                os.remove(path)
                n += 1
        os.remove(lst)
    return n


def keep_disabled_clips():
    """(FOREIGNSETS, 2026-12-09) a look whose own animation sets carry its '___'-disabled clips keeps them disabled; when
    another mod's sets were left out (look_clips: 'enable_clips'), nothing carries them (her sprint clip was gone and
    the glider opened while sprinting): they get their names back as for a look with no sets."""
    return bool(ANIM_SETS) and not ANIM_SETS.get('enable_clips')


def anim_copy(src, dst, new_name, keep_disabled=False):
    """Write a copy of Player_Animation.sbfres with its inner FRES name renamed (same length: PlayerVAnimation /
    PlayerMAnimation, 16 bytes) and all dictionaries rebuilt so vanilla and mod-look partner figures never collide."""
    import struct
    import bfres_rename
    raw = bytes(src) if isinstance(src, (bytes, bytearray)) else open(src, 'rb').read()
    if not keep_disabled:  # (a look with its own animation sets keeps them disabled: her sets carry those names)
        raw = enable_disabled_clips(raw)  # (look_clips.py: the mod's '___' disabled clips back to their plain names)
    yaz = raw[:4] == b'Yaz0'
    d = bytearray(oead.yaz0.decompress(raw) if yaz else raw)
    ok = False
    if d[:4] == b'FRES':
        off = struct.unpack_from('<I', d, 0x10)[0]
        n = struct.unpack_from('<H', d, off - 2)[0] if off >= 2 else 0
        if len(new_name) == n and d[off + n] == 0:
            dicts = bfres_rename.find_dicts(d)
            d[off:off + n] = new_name.encode('ascii')
            bfres_rename.rebuild(d, dicts)
            ok = True
    if yaz:
        align = struct.unpack_from('>I', raw, 8)[0]
        d = oead.yaz0.compress(bytes(d), data_alignment=align, level=6)
    with open_new(dst) as f:
        f.write(bytes(d))
    return ok


# (2026-12-05, GitHub #53) A model whose material's shader asks for a sampler the material does not have crashes the
# game when it is drawn (Linkle 3.0.1's Fierce Deity chest, Armor_225: its Upper materials point the shader at "_gn0" /
# "_gn1", which they lack; FUN_7100f9d474 reads past the material's texture list -> read at 0x2090). On the Switch the
# stray read happens to land on something harmless. SWMM repairs this when it installs a mod (it points such a sampler
# at the material's first one), but the co-op looks and per-mod layers are built from the mod's own package, so they
# kept the broken file: the player wearing the armor as a co-op look crashed (2026-12-05 probe_fiercel4.sh), with
# plain SWMM it did not. Same rule here (own code; BFRES Switch v0.5 layout). SAVAGEWIND_COOP_SAMPLERFIX=0: off.
SAMPLER_FIX = os.environ.get('SAVAGEWIND_COOP_SAMPLERFIX') != '0'


def repair_dangling_samplers(raw):
    """Decompressed BFRES bytes -> (fixed bytes, [what]) when some shader sampler pointed at a sampler its material
    lacks (now the material's first sampler), else None."""
    import struct
    if raw[:4] != b'FRES' or raw[0xc:0xe] != b'\xff\xfe' or len(raw) < 0xc0:
        return None
    n = len(raw)

    def u16(o):
        return struct.unpack_from('<H', raw, o)[0] if 0 <= o <= n - 2 else None

    def u32(o):
        return struct.unpack_from('<I', raw, o)[0] if 0 <= o <= n - 4 else None

    def u64(o):
        return struct.unpack_from('<Q', raw, o)[0] if 0 <= o <= n - 8 else None

    def string(o):
        ln = u16(o)
        return None if ln is None or o + 2 + ln > n else bytes(raw[o + 2:o + 2 + ln])

    def dict_keys(o):  # the name pointers of a _DIC (entry 0 is the root)
        if not o:
            return []
        cnt = u32(o + 4)
        if cnt is None or cnt > 4096:
            return None
        keys = [u64(o + 8 + 16 * k + 8) for k in range(1, cnt + 1)]
        return None if any(k is None for k in keys) else keys

    out = None
    what = []
    models, nmodels = u64(0x28), u16(0xbc)
    if not models or not nmodels:
        return None
    for mi in range(nmodels):
        m = models + 0x78 * mi
        mats, nmats = u64(m + 0x40), u16(m + 0x6c)
        if not mats or not nmats:
            continue
        for i in range(nmats):
            o = mats + 0xb8 * i
            names = dict_keys(u64(o + 0x50) or 0)
            if not names:
                continue
            have = {string(p) for p in names}
            sa = u64(o + 0x28)
            if not sa:
                continue
            keys = dict_keys(u64(sa + 0x28) or 0)
            values = u64(sa + 0x20)
            if not keys or not values:
                continue
            for j, key in enumerate(keys):
                slot = values + 8 * j
                target = u64(slot)
                if target is None or string(target) in have:
                    continue
                if out is None:
                    out = bytearray(raw)
                struct.pack_into('<Q', out, slot, names[0])
                what.append(f'{(string(key) or b"?").decode("ascii", "replace")} -> '
                            f'{(string(names[0]) or b"?").decode("ascii", "replace")} '
                            f'(was {(string(target) or b"?").decode("ascii", "replace")})')
    return (bytes(out), what) if out is not None else None


def sampler_fixed_file(raw, label):
    """A model file's bytes (Yaz0 or not) with repair_dangling_samplers applied, or None when nothing changed."""
    import struct
    import oead
    if not SAMPLER_FIX:
        return None
    yaz = raw[:4] == b'Yaz0'
    try:
        d = bytes(oead.yaz0.decompress(raw)) if yaz else bytes(raw)
    except Exception:
        return None
    r = repair_dangling_samplers(d)
    if r is None:
        return None
    fixed, what = r
    print(f'{label}: material samplers that do not exist pointed at ones that do (#53): {", ".join(what[:6])}'
          f'{" ..." if len(what) > 6 else ""}')
    if yaz:
        return bytes(oead.yaz0.compress(fixed, data_alignment=struct.unpack_from('>I', raw, 8)[0], level=6))
    return fixed


def look_copy(src, dst, prefix, tex=None, extra_renames=None):
    """(mod looks) Write a CoopV_/CoopM_ model copy with its INNER name renamed the same length (Armor_001 ->
    CoopV_001, Armor_001.Tex -> CoopV_001.Tex, Link -> LnkV): the game keeps loaded models by the name inside the
    file (FUN_710155a2ac -> FUN_7100fafaec), so a copy that keeps the plain name mixes with the plain file (crash,
    2026-11-28 test_look.sh). Returns False when the name isn't one this knows (then it is copied as it is)."""
    import struct
    import oead
    raw = bytes(src) if isinstance(src, (bytes, bytearray)) else open(src, 'rb').read()  # (bytes: from a pack)
    yaz = raw[:4] == b'Yaz0'
    d = bytearray(oead.yaz0.decompress(raw) if yaz else raw)
    ok = False
    if d[:4] == b'FRES':
        off = struct.unpack_from('<I', d, 0x10)[0]
        n = struct.unpack_from('<H', d, off - 2)[0] if off >= 2 else 0
        name = bytes(d[off:off + n]).decode('ascii', 'replace')
        base = name[:-4] if name.endswith('.Tex') else name
        new = look_folder(base, prefix)
        new = new + name[len(base):] if new else ''
        if new and len(new) == n and d[off + n] == 0:
            import bfres_rename
            # (the name string is pooled: Link's model unit "Link" is the same string, the key of a dictionary
            # whose tree depends on the name's bits. Rebuild every tree after renaming, or the game's lookup of
            # the unit fails: 2026-11-28 test_look.sh, crash loading LnkV in FUN_7100f7620c)
            dicts = bfres_rename.find_dicts(d)
            d[off:off + n] = new.encode('ascii')
            bfres_rename.rebuild(d, dicts)
            ok = True
            # The textures too (Armor_001_Hood_Alb.0 -> CoopV_001_Hood_Alb.0, names from the copy's own .Tex file):
            # the game keeps loaded textures by name across models, so with the plain names a copy drew the local
            # Link's (or another dye's) textures (2026-11-28 test_look.sh: black hood, red tunic).
            if tex is not None:
                traw = bytes(tex) if isinstance(tex, (bytes, bytearray)) else open(tex, 'rb').read()
                names = bfres_rename.texture_names(bytes(oead.yaz0.decompress(traw)) if traw[:4] == b'Yaz0' else traw)
                if not bfres_rename.rename(d, names, base.encode('ascii'), new[:len(base)].encode('ascii')):
                    print(f'warning: {dst}: no texture renamed')
            # (2026-11-30, issue #16) Cross-model texture references: Armor_Default (hair!) and bare-skin armors
            # (Armor_005, sleeveless outfits...) reference Link_Hair_* / Link_Skin_* from Link.Tex.sbfres (or
            # Armor_Default_*). Rename those sampler strings to LnkV/LnkM and CoopV_Default/CoopM_Default too!
            if not name.endswith('.Tex') and extra_renames:
                base_b = base.encode('ascii')
                for xnames, old_pfx, new_pfx in extra_renames:
                    if xnames and base_b != old_pfx:
                        bfres_rename.rename(d, xnames, old_pfx, new_pfx)
    if SAMPLER_FIX and not dst.endswith('.Tex.sbfres'):
        r = repair_dangling_samplers(bytes(d))
        if r is not None:
            d = bytearray(r[0])
            print(f'{os.path.basename(dst)}: material samplers that do not exist pointed at ones that do (#53): '
                  f'{", ".join(r[1][:6])}{" ..." if len(r[1]) > 6 else ""}')
    if yaz:
        align = struct.unpack_from('>I', raw, 8)[0]
        d = oead.yaz0.compress(bytes(d), data_alignment=align, level=6)
    with open_new(dst) as f:
        f.write(bytes(d))
    return ok


def _skel_bones(d):
    """(2026-12-02 figures2) Every FSKL of a decompressed BFRES (Switch v0.5): a list of (bone offset, name, flags)."""
    import struct
    out = []
    i = d.find(b'FSKL')
    while i >= 0:
        barr = struct.unpack_from('<Q', d, i + 0x18)[0]
        n = struct.unpack_from('<H', d, i + 0x3c)[0]
        bones = []
        if 0 < barr < len(d) and n < 2048:
            for k in range(n):
                a = barr + k * 0x50
                no = struct.unpack_from('<Q', d, a)[0]
                ln = struct.unpack_from('<H', d, no)[0]
                bones.append((a, bytes(d[no + 2:no + 2 + ln]).decode('utf-8', 'replace'),
                              struct.unpack_from('<I', d, a + 36)[0]))
        out.append(bones)
        i = d.find(b'FSKL', i + 4)
    return out


def _skel_world(d, bones):
    """Rest-pose world positions {name: (x, y, z)} of one _skel_bones skeleton (euler or quaternion rotations)."""
    import math
    import struct

    def mm(a, b):
        return [[sum(a[i][k] * b[k][j] for k in range(3)) for j in range(3)] for i in range(3)]

    def mv(a, v):
        return [sum(a[i][k] * v[k] for k in range(3)) for i in range(3)]

    w = []
    for a, _nm, fl in bones:
        x, y, z, q = struct.unpack_from('<4f', d, a + 52)
        if fl & 0x1000:
            cx, sx, cy, sy, cz, sz = math.cos(x), math.sin(x), math.cos(y), math.sin(y), math.cos(z), math.sin(z)
            r = [[cy * cz, cz * sx * sy - cx * sz, cx * cz * sy + sx * sz],
                 [cy * sz, cx * cz + sx * sy * sz, cx * sy * sz - cz * sx], [-sy, cy * sx, cx * cy]]
        else:
            r = [[1 - 2 * (y * y + z * z), 2 * (x * y - z * q), 2 * (x * z + y * q)],
                 [2 * (x * y + z * q), 1 - 2 * (x * x + z * z), 2 * (y * z - x * q)],
                 [2 * (x * z - y * q), 2 * (y * z + x * q), 1 - 2 * (x * x + y * y)]]
        t = list(struct.unpack_from('<3f', d, a + 68))
        parent = struct.unpack_from('<h', d, a + 26)[0]
        if 0 <= parent < len(w):
            pr, pt = w[parent]
            w.append((mm(pr, r), [p + s for p, s in zip(pt, mv(pr, t))]))
        else:
            w.append((r, t))
    return {nm: w[i][1] for i, (_a, nm, _fl) in enumerate(bones)}


# (2026-12-02 figures2, user report: Zelda's hair not attached to her head) A look's armor model can carry a skeleton
# with other rest proportions than the body it is worn on: Zelda's Ballad's Armor_Default_Head (her hair) is rigged on
# Npc_Zelda_Miko's skeleton (179 bones, Head at 1.603 m) while her body (Link.sbfres) has Link's (Head at 1.518 m).
# The real player's armor model is bound to the body's skeleton (bone matrices by name), so it sits right; our armor
# puppets animate their OWN skeleton, so her hair floated ~8 cm above and behind her head. Fix: every bone of a look's
# armor model that the look's body also has gets the body's rest scale / rotation / translation (the vertices keep
# their own bind matrices), so the puppet's bones land where the body's do, as with the game's binding. Bones the
# body lacks (hair strands) keep their rest pose relative to their parent. SAVAGEWIND_COOP_LOOKSKELFIX=0: off.
LOOK_SKEL_FIX = os.environ.get('SAVAGEWIND_COOP_LOOKSKELFIX') != '0'
LOOK_SKEL_TRUNK = ('Skl_Root', 'Spine_1', 'Spine_2', 'Neck', 'Head', 'Waist')


def align_look_skeletons(out, prefix, body_folder):
    """Align the rest pose of Model/<prefix>*.sbfres skeletons to Model/<body_folder>.sbfres (see LOOK_SKEL_FIX)."""
    import glob
    import struct
    if not LOOK_SKEL_FIX:
        return 0
    body_path = os.path.join(out, 'Model', f'{body_folder}.sbfres')
    if not os.path.isfile(body_path):
        return 0
    bd = bytes(unyaz(open(body_path, 'rb').read()))
    body, body_w = {}, {}
    for bones in _skel_bones(bd)[:1]:
        body_w = _skel_world(bd, bones)
        for a, nm, fl in bones:
            body[nm] = (fl & 0x1000, bd[a + 40:a + 80])  # (scale 3f, rotation 4f, translation 3f)
    fixed_files = 0
    for path in sorted(glob.glob(os.path.join(out, 'Model', f'{prefix}*.sbfres'))):
        if path.endswith('.Tex.sbfres'):
            continue
        raw = open(path, 'rb').read()
        yaz = raw[:4] == b'Yaz0'
        d = bytearray(oead.yaz0.decompress(raw) if yaz else raw)
        if d[:4] != b'FRES':
            continue
        changed = 0
        for bones in _skel_bones(d):
            # (only a skeleton whose trunk sits elsewhere: the mods' arm / finger rest poses differ a lot from Link's
            # but are animated over, and the figures that use them look right; left alone)
            sw = _skel_world(d, bones)
            if not any(n in sw and n in body_w and max(abs(p - q) for p, q in zip(sw[n], body_w[n])) > 0.01
                       for n in LOOK_SKEL_TRUNK):
                continue
            for a, nm, fl in bones:
                b = body.get(nm)
                if b is None or b[0] != (fl & 0x1000) or bytes(d[a + 40:a + 80]) == b[1]:
                    continue
                d[a + 40:a + 80] = b[1]
                changed += 1
        if not changed:
            continue
        if yaz:
            d = oead.yaz0.compress(bytes(d), data_alignment=struct.unpack_from('>I', raw, 8)[0], level=6)
        tmp = path + '.tmp'
        with open_new(tmp) as f:
            f.write(bytes(d))
        os.replace(tmp, path)  # (a fresh file: never write through a hard link to a mod's file)
        fixed_files += 1
        print(f'look skeleton: {os.path.basename(path)}: {changed} bone(s) set to {body_folder}\'s rest pose')
    return fixed_files


def _tex_names_from(src):
    if src is None:
        return set()
    import bfres_rename
    raw = bytes(src) if isinstance(src, (bytes, bytearray)) else open(src, 'rb').read()
    return bfres_rename.texture_names(unyaz(raw))


MODS_MANIFEST = 'savagewind-mods.txt'  # (the game's list of the mods in an overlay; runtime/mods.c logs it)
LAYER_EXCLUDE = {}  # (2026-12-04, #44) layer dir -> relative paths link_mods leaves out of that layer
LAYER_EXCLUDE_LOW = {}  # (LOOKLEAK) layer dir -> the same for a packed character mod's files, in lower case
# (#98, 2026-12-09, FALLBACKSAFE) with a character look, a --world-fallback layer (SWMM's merged overlay, or a packed
# world mod's files taken from it) never brings the shared boot/title packs or player files: SWMM's merged copies of
# those hold the character mods' changes too (Zelda's Ballad's Pack/Title.pack closed the plain-Link player's game on
# the title screen). Off: SAVAGEWIND_COOP_FALLBACKSAFE=0.
FALLBACK_SHARED = re.compile(r'(?i)^(Pack/|aoc/[^/]+/Pack/|Actor/Pack/(Armor_|GameROMPlayer|Dm_)|Model/(Link|Armor_|Player_)|'
                             r'Sound/Resource/PlayerVoice|System/)')
LAYER_EXCLUDE_RE = {}  # layer dir -> (regex, list that collects what it left out)


WORLD_PACKS = []  # (WORLDPACKS) SWMM merged overlays whose game packs are taken beside a character look
WORLD_PACKS_LOOK_LOW = set()  # their look files (lower case, plain names) put back to the game's in those packs
WORLD_PACKS_OWN_LOW = set()  # the world mods' own files (plain names): never put back, even when the look changes them too


def aoc_game_file(*parts):
    """The game's own add-on content file (e.g. Pack/AocMainField.pack): <extracted>/aoc1/<parts> on this layout,
    <extracted>/aoc1/romfs/<parts> on others; aoc2 too. None when not found."""
    root = os.path.dirname(GAME.rstrip('/\\'))
    for aoc in ('aoc1', 'aoc2'):
        for sub in ((), ('romfs',)):
            p = os.path.join(root, aoc, *sub, *parts)
            if os.path.isfile(p):
                return p
    return None


def world_packs(out):
    """(WORLDPACKS, 2026-12-15, discussion 15 xmysteriio: Zelda's Ballad + Second Wind sat on the loading screen for
    ever) A packed world mod's files that sit inside the game's packs (Second Wind: 6023, its Bootup.pack actor and
    cooking lists, its TitleBG.pack maps...) only exist merged in SWMM's Pack/*.pack. Beside a character look those
    packs were left out (FALLBACKSAFE: they hold the look's changes too, and Ballad's Title.pack closed a plain-Link
    player's game), so the mod's other files met stock lists. Now each merged pack is taken with the look's files in
    it put back to the game's (the look's own SWMM file list + the look file patterns); text (Message/) stays merged
    (the world mod's item names). A pack the build already wrote gets the world changes on top.
    SAVAGEWIND_COOP_WORLDPACKS=0: off."""
    if not WORLD_PACKS or os.environ.get('SAVAGEWIND_COOP_WORLDPACKS') == '0':
        return
    def plain(n):
        return re.sub(r'\.s(\w+)$', r'.\1', n).lower()
    def is_look(n):
        if n.startswith('Message/'):
            return False
        if plain(n) in WORLD_PACKS_OWN_LOW:  # (Second Wind changes Event/EventInfo too: kept merged, else it crashed)
            return False
        return (n.lower() in WORLD_PACKS_LOOK_LOW or plain(n) in WORLD_PACKS_LOOK_LOW
                or bool(LOOK_PACK_RE.match(n)) or bool(LOOK_EXTRA_RE.match(n)) or n in KEEP_GAME_PACK_FILES)
    def read_sarc(path):
        raw = open(path, 'rb').read()
        return oead.Sarc(unyaz(raw)), raw[:4] == b'Yaz0'
    wrote, reverted, total, look_packs, new_packs = [], 0, 0, [], []
    for mdir in WORLD_PACKS:
        for root, _dirs, files in os.walk(mdir):
            for f in files:
                if not f.endswith('.pack'):
                    continue
                mp = os.path.join(root, f)
                rel = os.path.relpath(mp, mdir).replace(os.sep, '/')
                parts = rel.split('/')
                if not (len(parts) == 2 and parts[0] == 'Pack' or len(parts) == 4 and parts[0] == 'aoc'
                        and parts[2] == 'Pack'):
                    continue
                if parts[0] == 'Pack':
                    gp = os.path.join(GAME, *parts)
                else:
                    # (AOCPACKS, 2026-12-16, discussion 15: Second Wind's anvils missing beside Zelda's Ballad) the
                    # extracted add-on content is <extracted>/aoc1/Pack/... (no romfs folder); this looked only in
                    # aoc1/romfs/, found no game pack and skipped every aoc pack silently: Second Wind's
                    # AocMainField.pack (its overworld map pieces) never reached a look build.
                    gp = aoc_game_file(*parts[2:])
                if not gp or not os.path.isfile(gp):
                    # (AOCPACKS) a pack the game does not have is the world mod's own (Second Wind's new shrines
                    # aoc/0010/Pack/Dungeon200.pack, Dungeon201.pack): no look files to put back, taken whole
                    dst = os.path.join(out, *parts)
                    try:
                        looky = [x.name for x in read_sarc(mp)[0].get_files() if is_look(x.name)]
                    except (OSError, RuntimeError, ValueError) as e:
                        looky = [f'(unreadable: {e})']
                    if looky:
                        print(f'mods: WARNING: world pack {rel} (not in the game) holds look files '
                              f'({", ".join(looky[:3])}); left out')
                        continue
                    if not os.path.isfile(dst):
                        os.makedirs(os.path.dirname(dst), exist_ok=True)
                        if os.path.islink(dst):
                            os.remove(dst)
                        with open(mp, 'rb') as src, open_new(dst) as fh:
                            shutil.copyfileobj(src, fh, 1 << 20)
                        wrote.append(rel)
                        new_packs.append(rel)
                    continue
                try:
                    msarc, _y = read_sarc(mp)
                    gsarc, _gy = read_sarc(gp)
                except (OSError, RuntimeError, ValueError) as e:
                    print(f'mods: WARNING: world pack {rel}: {e}')
                    continue
                gfiles = {x.name: bytes(x.data) for x in gsarc.get_files()}
                change = {}
                for x in msarc.get_files():
                    data = bytes(x.data)
                    if gfiles.get(x.name) == data:
                        continue
                    if is_look(x.name):
                        reverted += 1
                        continue
                    change[x.name] = data
                if not change:
                    continue
                dst = os.path.join(out, *parts)
                base = gsarc
                if os.path.isfile(dst):
                    try:
                        base, _by = read_sarc(dst)
                    except (OSError, RuntimeError, ValueError):
                        base = gsarc
                w = oead.SarcWriter.from_sarc(base)
                for n, data in change.items():
                    w.files[n] = data
                _align, data = w.write()
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                if os.path.islink(dst) or os.path.isfile(dst):
                    os.remove(dst)  # (never write through a hard link into SWMM's or the game's file)
                with open_new(dst) as fh:
                    fh.write(bytes(data))
                wrote.append(rel)
                total += len(change)
                # (WORLDPACKS, 2026-12-15: a Linkle player sat on the loading screen with Second Wind) a look player's
                # game reads the look's own copy of the pack (coop_look*/Pack/TitleBG.pack): the world changes go
                # into it too (the look's own files in it stay).
                for ld in sorted(os.listdir(out)):
                    lp = os.path.join(out, ld, *parts)
                    if not ld.startswith('coop_look') or not os.path.isfile(lp):
                        continue
                    try:
                        lsarc, _ly = read_sarc(lp)
                    except (OSError, RuntimeError, ValueError) as e:
                        print(f'mods: WARNING: world pack {ld}/{rel}: {e}')
                        continue
                    lw = oead.SarcWriter.from_sarc(lsarc)
                    for n, data in change.items():
                        lw.files[n] = data
                    _la, ldata = lw.write()
                    with open_new(lp) as fh:
                        fh.write(bytes(ldata))
                    look_packs.append(f'{ld}/{rel}')
    if wrote:
        with open(os.path.join(out, 'coop_mod_files_worldpacks.txt'), 'w', encoding='utf-8') as lf:
            lf.write('\n'.join(wrote) + '\n')
    print(f'mods: world packs beside the character look: {len(wrote)} pack(s) from SWMM\'s merged overlay with '
          f'{total} world file(s); {reverted} look file(s) in them kept as the game\'s')
    if new_packs:
        print(f'mods: world packs the game does not have, taken whole: {", ".join(new_packs)}')
    if look_packs:
        print(f'mods: world files also put into the looks\' own packs: {", ".join(look_packs)}')


MOD_QUESTS_FILE = 'coop_quests.txt'
# (MODQUESTS) steps that are moments, not progress (the hand-made vanilla list leaves such steps out too)
MOD_QUEST_SKIP_STEP = re.compile(r'(?i)(fail|warning|retire|escape|again|naked|ifgetoff|retry|forcestop|cancel|reset)')


def write_mod_quests(out):
    """(MODQUESTS, 2026-12-15, so Second Wind's quests are shared too) Shared progression shares a fixed
    list of the game's quests (runtime coop/world.inc quest_steps). The quests a mod adds (Second Wind: SaveOrdon,
    the Ordon side quests...) were each player's own. The build reads the quest list the game will use (the overlay's
    or the mods' Pack/TitleBG.pack, or a loose Quest/QuestProduct.sbquestpack) and writes every quest the game itself
    does not have to coop_quests.txt, one 'Name:Step,Step' line per quest (+ 'Activated', minus minigames and failure
    steps) and 'dep:Flag' lines for their step dependency flags; the runtime adds them to the shared quest steps.
    SAVAGEWIND_COOP_MODQUESTS=0: no file."""
    dst = os.path.join(out, MOD_QUESTS_FILE)
    if os.path.isfile(dst):
        os.remove(dst)
    if os.environ.get('SAVAGEWIND_COOP_MODQUESTS') == '0':
        return

    def load(path, inner):
        try:
            raw = unyaz(open(path, 'rb').read())
            if inner:
                f = oead.Sarc(raw).get_file(inner)
                if f is None:
                    return None
                raw = unyaz(bytes(f.data))
            return oead.byml.from_binary(raw)
        except (OSError, RuntimeError, ValueError):
            return None
    qrel = ('Quest', 'QuestProduct.sbquestpack')
    inner = 'Quest/QuestProduct.sbquestpack'
    game = load(os.path.join(GAME, 'Pack', 'TitleBG.pack'), inner)
    if game is None:
        return
    mod = None
    loose = game_file(*qrel)
    if os.path.isfile(loose) and os.path.normcase(loose) != os.path.normcase(os.path.join(GAME, *qrel)):
        mod = load(loose, None)
    for cand in (os.path.join(out, 'Pack', 'TitleBG.pack'), game_file('Pack', 'TitleBG.pack')):
        if mod is None and os.path.isfile(cand) and os.path.normcase(cand) != os.path.normcase(
                os.path.join(GAME, 'Pack', 'TitleBG.pack')):
            mod = load(cand, inner)
    if mod is None:
        return
    flags_known = None  # (the mods' game data flag names: every written flag must exist there)
    for cand in (os.path.join(out, 'Pack', 'Bootup.pack'), game_file('Pack', 'Bootup.pack')):
        if flags_known is None and os.path.isfile(cand):
            try:
                gd = oead.Sarc(unyaz(bytes(oead.Sarc(unyaz(open(cand, 'rb').read()))
                                           .get_file('GameData/gamedata.ssarc').data)))
                flags_known = set()
                for f in gd.get_files():
                    for _k, arr in oead.byml.from_binary(bytes(f.data)).items():
                        for e in arr:
                            flags_known.add(str(e['DataName']))
            except (OSError, RuntimeError, ValueError, AttributeError, KeyError, TypeError):
                flags_known = None
    have = {str(q['Name']) for q in game}
    game_flags = set()
    for q in game:
        for st in q.get('Steps', []):
            try:
                game_flags.add(str(st['NextFlag']) if 'NextFlag' in st else f"{q['Name']}_{st['Name']}")
            except (KeyError, TypeError):
                pass
    lines, names, dropped, changed = [], [], 0, []
    def add(fl, kind):
        nonlocal dropped
        if not re.match(r'^[\w.-]{1,90}$', fl) or f'{kind}:{fl}' in lines:
            return
        if flags_known is not None and fl not in flags_known:
            dropped += 1
            return
        lines.append(f'{kind}:{fl}')
    for q in mod:
        try:
            name = str(q['Name'])
        except (KeyError, TypeError):
            continue
        if name.startswith('MiniGame') or not re.match(r'^[\w.-]{1,60}$', name):
            continue
        own = name not in have  # (a game quest the mod changed: only the steps the game's own quest does not have)
        if own:
            names.append(name)
            add(f'{name}_Activated', 'q')
        for st in q.get('Steps', []):
            try:
                sn = str(st['Name'])
            except (KeyError, TypeError):
                continue
            if MOD_QUEST_SKIP_STEP.search(sn):
                continue
            nf = str(st['NextFlag']) if 'NextFlag' in st else ''  # (the step's real flag: LaboursHero Step1 -> _Step01)
            fl = nf or f'{name}_{sn}'
            if own or fl not in game_flags:
                if not own and fl not in changed:
                    changed.append(fl)
                add(fl, 'q')
        for dep in (q.get('StepDependencyFlags', []) if own else []):
            try:
                add(str(dep['Flag']) if 'Flag' in dep else '', 'dep')
            except (KeyError, TypeError):
                pass
    if dropped:
        print(f'mods: {dropped} quest step flag(s) not in the mods\' game data left out')
    if changed:
        print(f'mods: {len(changed)} new step(s) in the game\'s own quests shared too ({", ".join(changed[:6])}'
              + (' ...)' if len(changed) > 6 else ')'))
    if lines:
        with open(dst, 'w', encoding='utf-8', newline='\n') as fh:
            fh.write('\n'.join(lines) + '\n')
        print(f'mods: {len(names)} quest(s) the mods add are shared with Shared progression: {", ".join(names[:10])}'
              + (' ...' if len(names) > 10 else ''))


def report_fallback_safe():
    """(#98, FALLBACKSAFE) log what the SWMM-merged fallback layers left out (shared packs, player files)."""
    for d, (_re, left) in LAYER_EXCLUDE_RE.items():
        if left:
            print(f'mods: {len(left)} shared pack / player files of {d} left out beside the character look '
                  f'(e.g. {", ".join(sorted(left)[:4])})')


def tree_rels(d):
    """Every file's path relative to d ('/' separators)."""
    rels = set()
    if d and os.path.isdir(d):
        for root, dirs, files in os.walk(d):
            for name in files:
                rels.add(os.path.relpath(os.path.join(root, name), d).replace(os.sep, '/'))
    return rels


def look_packed_rels(d):
    """(LOOKLEAK, 2026-12-10, GitHub #104 "Zelda's tutorial voice is gone, also for the player who is Link") The game
    files a SWMM-packed character mod changed, in lower case. Its package only holds packed names (and the converted
    folder only its models), so the whole merged overlay, taken for another mod without a usable package (Better Link
    House), still brought the character mod's cutscenes, voices and icons in, for every player. SWMM's manifest lists
    the files; without one, the packed names. SAVAGEWIND_COOP_LOOKLEAK=0: off."""
    rels = set()
    if os.environ.get('SAVAGEWIND_COOP_LOOKLEAK') == '0':
        return rels
    for man in (os.path.join(os.path.dirname(d.rstrip('/\\')), 'swmm-manifest.yml'), os.path.join(d, 'manifest.yml')):
        try:
            with open(man, encoding='utf-8-sig', errors='replace') as fh:
                lines = fh.read().splitlines()
        except OSError:
            continue
        pre = ''
        for ln in lines:
            t = ln.strip()
            if t.startswith('- '):
                r = t[2:].strip().strip('"\'').replace('\\', '/').lower()
                rels.update((pre + r, 'aoc/0010/' + r) if pre else (r,))
            elif t.endswith(':'):
                pre = 'aoc/' if t == 'aoc:' else ''
    for r in SWMM_PACKED_OTHERS.get(os.path.normcase(os.path.abspath(d)), (set(),))[0]:
        r = re.sub(r'\.zst?$', '', r.lower())
        stem, ext = os.path.splitext(r)
        rels.update((r, stem + '.s' + ext[1:]))
        if r.startswith('eventflow/'):
            rels.add('event/' + os.path.basename(stem) + '.sbeventpack')
    return rels


def write_mods_manifest(out, names):
    """(2026-12-04, #44) savagewind-mods.txt in the overlay: one mod per line, highest priority first. Removed first so
    a hard link left by an older build (a mod's own copy) is never written through."""
    path = os.path.join(out, MODS_MANIFEST)
    if os.path.lexists(path):
        os.remove(path)
    names = [' '.join(n.split()) for n in names if n and n.strip()]
    if not names:
        return
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        for n in names:
            f.write(n + '\n')
    print(f'mods: {MODS_MANIFEST}: {len(names)} mod(s): {"; ".join(names)}')


def link_mods(layers, out):
    """Hard-link (or copy) every mod file the overlay doesn't have yet across all layers (highest priority first);
    returns (linked, copied, kept co-op). The list is written BEFORE linking: the next run removes every listed link
    before writing anything, so this script never writes into a linked file."""
    import shutil
    todo, kept, seen_rel = [], 0, set()
    for layer_dir, skip_top, _label in layers:
        excl = LAYER_EXCLUDE.get(layer_dir, ())
        excl_low = LAYER_EXCLUDE_LOW.get(layer_dir, ())
        for root, dirs, files in os.walk(layer_dir):
            dirs[:] = [d for d in sorted(dirs) if not d.startswith('.')]
            at_top = (root == layer_dir)
            for name in sorted(files):
                if name.startswith('.'):
                    continue
                if at_top and skip_top and is_ignored_top_file(name):
                    continue
                src = os.path.join(root, name)
                rel = os.path.relpath(src, layer_dir).replace(os.sep, '/')
                if rel.startswith('coop_') or rel == MOD_LIST or rel == MODS_MANIFEST:
                    continue
                if rel in excl or rel.lower() in excl_low:
                    continue
                exre = LAYER_EXCLUDE_RE.get(layer_dir)
                if exre and exre[0].match(rel):
                    exre[1].append(rel)
                    continue
                if rel in seen_rel:
                    continue
                if rel.endswith('.pack') and not pack_file_ok(src):
                    continue  # (#69: a stub under a .pack name; a lower layer's real pack may still come)
                seen_rel.add(rel)
                if rel.startswith('Pack/') and rel.endswith('.pack') and rel not in PACK_LOOKS:
                    # (2026-11-30) a 0.7.0/BNP pack is a patch (Zelda ships Bootup/Title/TitleBG only): merge it into
                    # the game's full pack, or the game boots from a pack missing most of its entries
                    if LOOKS_ONLY:
                        continue  # (no look entry changes in it: the game's own pack stays)
                    todo.append((('pack', src, rel, False), rel))
                    continue
                if rel in PACK_LOOKS:  # (a pack with look files: the mods' one for the mods' look, a plain copy)
                    # (2026-11-30) a 0.7.0/BNP pack is often a PATCH (only changed entries): merge it into the
                    # game's full pack. The look copy gets every mod entry, the plain copy the game's look entries.
                    todo.append((('pack', src, rel, False), f'{LINK_DIR}/{rel}'))
                    if not LOOKS_ONLY:
                        todo.append((('pack', src, rel, True), rel))
                    continue
                m = LOOK_RE.match(rel)
                if (m and m.group(1) in LOOK) or (LOOK and (rel in LOOK_SOUNDS or LOOK_EXTRA_RE.match(rel))):
                    todo.append((src, f'{LINK_DIR}/{rel}'))
                    if m:
                        todo.append((src, f'Model/{look_folder(m.group(1), LINK_M_PREFIX)}{rel[6 + len(m.group(1)):]}'))
                    continue
                if LOOKS_ONLY:
                    continue  # (the mods' other files, e.g. UI/Event/Voice: not ours to apply)
                if os.path.exists(os.path.join(out, *rel.split('/'))):
                    kept += 1  # (a co-op file of the same name, e.g. ActorInfo, already built from the mods' one)
                    continue
                todo.append((src, rel))
    have = {rel for _src, rel in todo}
    vanilla_tb = None
    for folder in sorted(LOOK):
        for ext in ('.sbfres', '.Tex.sbfres'):
            game = os.path.join(GAME, 'Model', folder + ext)
            v_rel = f'Model/{look_folder(folder, "CoopV_")}{ext}'
            m_rel = f'Model/{look_folder(folder, LINK_M_PREFIX)}{ext}'
            if not os.path.isfile(game) and folder + ext in PACK_MODELS:  # (the model is inside a pack)
                mod, game = PACK_MODELS[folder + ext]
                if v_rel not in have:
                    todo.append((game, v_rel))
                if m_rel not in have:
                    todo.append((mod, m_rel))
            elif os.path.isfile(game):
                if v_rel not in have:
                    todo.append((game, v_rel))
                if m_rel not in have:  # (the mods change only one of the two)
                    todo.append((game, m_rel))
            else:
                if vanilla_tb is None:
                    tb_path = os.path.join(GAME, 'Pack', 'TitleBG.pack')
                    vanilla_tb = oead.Sarc(open(tb_path, 'rb').read()) if os.path.isfile(tb_path) else False
                if vanilla_tb:
                    gf = vanilla_tb.get_file('Model/' + folder + ext)
                    if gf is not None:
                        gb = bytes(gf.data)
                        if v_rel not in have:
                            todo.append((gb, v_rel))
                        if m_rel not in have:
                            todo.append((gb, m_rel))
    if MOD_PLAYER_ANIM is not None:
        todo.append((('anim', MOD_PLAYER_ANIM[1], 'PlayerVAnimation'), 'Model/PlayerVAnimation.sbfres'))
    if LINK_K >= 1:  # (2026-12-01) every look's figures get their OWN animation resource
        # A look that does not change the animation (Linkle) used to keep the plain Model/Player_Animation name for its
        # figure. On an instance whose own look DOES change it (Zelda) that plain name is Zelda's file, so the Linkle
        # figure animated with Zelda's clips (co-op issue #16: "Link uses her animations"). Give look 1 its own copy of
        # the look's animation (mod's when it has one, else the game's) named PlayerMAnimation; look 2+ keeps
        # Player<tag>Animation.
        own = MOD_PLAYER_ANIM[0] if MOD_PLAYER_ANIM is not None else _vanilla_player_anim()
        if own is not None:
            anim_m = 'PlayerMAnimation' if LINK_K <= 1 else f'Player{look_tag(LINK_K)}Animation'
            todo.append((('anim', own, anim_m), f'Model/{anim_m}.sbfres'))
    if GLIDER and LINK_K >= 1:  # (hairglider) this look's paraglider copy + the game's (for the vanilla puppet)
        mod_g, game_g = GLIDER
        for k, files in ((LINK_K, mod_g), (0, game_g)):
            gf = glider_folder(k)
            for n in GLIDER_FILES:
                todo.append((('glider', files[n], files[GLIDER_FILES[1]], 'Coop' + gf[-1] + '_'),
                             f'Model/{gf}{n[len(GLIDER_FOLDER):]}'))
    if ANIM_SETS:  # (za2) the look's extra animation sets as plain new files: its player and every figure load them
        have = {rel for _src, rel in todo}
        for a, raw in sorted(ANIM_SETS['files'].items()):
            if f'Model/{a}.sbfres' not in have:
                todo.append((raw, f'Model/{a}.sbfres'))
    with open(os.path.join(out, LINK_LIST), 'w', encoding='utf-8') as f:
        f.write(''.join(rel + '\n' for _src, rel in todo))
    srcs = {rel: src for src, rel in todo}
    link_tex_names = set()
    if 'Link' in LOOK:
        link_tex_names |= _tex_names_from(srcs.get('Model/LnkV.Tex.sbfres'))
        link_tex_names |= _tex_names_from(srcs.get(f'Model/{LINK_LNK_M}.Tex.sbfres'))
    default_tex_names = set()
    if 'Armor_Default' in LOOK:
        default_tex_names |= _tex_names_from(srcs.get('Model/CoopV_Default.Tex.sbfres'))
        default_tex_names |= _tex_names_from(srcs.get(f'Model/{LINK_M_PREFIX}Default.Tex.sbfres'))
    extra_v = [(link_tex_names, b'Link', b'LnkV'), (default_tex_names, b'Armor_Default', b'CoopV_Default')]
    extra_m = [(link_tex_names, b'Link', LINK_LNK_M.encode()), (default_tex_names, b'Armor_Default',
                                                                 (LINK_M_PREFIX + 'Default').encode())]
    linked = copied = 0
    lo, hi, what = _MOD_SPAN
    progress(lo, f'copying {what or "the mod files"}')
    n_todo = max(1, len(todo))
    for ti, (src, rel) in enumerate(todo):
        if ti % 20 == 0:
            progress(lo + (hi - lo) * ti / n_todo, f'{what}: file {ti + 1}/{n_todo}' if what else f'mod file {ti + 1}/{n_todo}')
        dst = os.path.join(out, *rel.split('/'))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if isinstance(src, tuple):
            if src[0] == 'pack':  # ('pack', layer's pack, rel, plain): the game's pack + the mod's entries
                game_path = os.path.join(GAME, src[2])
                if not os.path.isfile(game_path):
                    print(f'warning: {src[2]}: the game has no such pack; skipped')
                    continue
                base = oead.Sarc(open(game_path, 'rb').read())
                try:
                    mod = oead.Sarc(open(src[1], 'rb').read())
                except Exception:
                    print(f'warning: {src[2]}: the mod file is not a pack; copied as it is')
                    try:
                        os.link(src[1], dst)
                        linked += 1
                    except OSError:
                        shutil.copy2(src[1], dst)
                        copied += 1
                    continue
                w = oead.SarcWriter.from_sarc(base)
                look_names = PACK_LOOKS.get(src[2], {}) if src[3] else {}
                only = PACK_LOOKS.get(src[2], {}) if LOOKS_ONLY else None  # (looks-only: those entries and no others)
                for f in mod.get_files():
                    if only is not None and f.name not in only:
                        continue
                    if f.name in look_names:
                        continue  # (plain: keep the game's look entry)
                    if f.name in KEEP_GAME_PACK_FILES:
                        continue  # (an older game's XLink2 tables: the game's own are what boots)
                    w.files[f.name] = (enable_disabled_clips(f.data) if f.name == 'Model/Player_Animation.sbfres'
                                       and f'{LINK_DIR}/' in dst.replace(os.sep, '/') and not keep_disabled_clips()
                                       else bytes(f.data))
                if ANIM_SETS and src[2] == ANIM_SETS['pack']:  # (za2) the look's own GameROMPlayer (extra sets)
                    if f'{LINK_DIR}/' in dst.replace(os.sep, '/'):
                        w.files[GP_REL] = ANIM_SETS['gp']
                    elif base.get_file(GP_REL) is not None:  # (the plain copy: the game's)
                        w.files[GP_REL] = bytes(base.get_file(GP_REL).data)
                elif GP_PATCH and src[2] == GP_PATCH['pack']:  # (the look's patched GameROMPlayer, completed)
                    if f'{LINK_DIR}/' in dst.replace(os.sep, '/'):
                        w.files[GP_REL] = GP_PATCH['gp']
                    elif base.get_file(GP_REL) is not None:  # (never the mod's bare patch in a plain copy)
                        w.files[GP_REL] = bytes(base.get_file(GP_REL).data)
                # (#119 LOOKGLIDERPACK) a look whose own paraglider comes as loose files (Linkle's "Umbrella Glider"
                # option): the game reads Item_Parastole2 from TitleBG.pack, which kept the game's glider, so the
                # player flew the vanilla one. The look's copy of the pack gets the look's glider.
                if (GLIDER and src[2] == 'Pack/TitleBG.pack' and f'{LINK_DIR}/' in dst.replace(os.sep, '/')
                        and os.environ.get('SAVAGEWIND_COOP_LOOKGLIDERPACK') != '0'):
                    put = [n for n in GLIDER_FILES if 'Model/' + n in w.files]
                    for n in put:
                        w.files['Model/' + n] = GLIDER[0][n]
                    if put:
                        print(f'look {LINK_K}: its own paraglider put into its {src[2]} ({", ".join(put)})')
                # (#119 LOOKANIMPACK, same cause) the option also ships its own loose Player_Animation (her umbrella
                # glide); the pack kept the base mod's, so she glided with both hands up as with the vanilla glider.
                # MOD_PLAYER_ANIM is the loose one when the look has one (mod_looks: loose after pack).
                if (MOD_PLAYER_ANIM is not None and src[2] == 'Pack/TitleBG.pack'
                        and f'{LINK_DIR}/' in dst.replace(os.sep, '/') and 'Model/Player_Animation.sbfres' in w.files
                        and os.environ.get('SAVAGEWIND_COOP_LOOKANIMPACK') != '0'):
                    want = MOD_PLAYER_ANIM[0]
                    in_mod = mod.get_file('Model/Player_Animation.sbfres')  # (what the pack has before the clip fix)
                    if in_mod is None or unyaz(want) != unyaz(bytes(in_mod.data)):
                        w.files['Model/Player_Animation.sbfres'] = (want if keep_disabled_clips()
                                                                    else enable_disabled_clips(want))
                        print(f'look {LINK_K}: its own loose Player_Animation put into its {src[2]}')
                with open_new(dst) as f:
                    f.write(bytes(w.write()[1]))
                copied += 1
                # (2026-12-01, per-look voices) the look's own voice bank as a loose file next to its pack, where the
                # runtime's voice player reads it (the game itself gets it from the pack)
                if f'{LINK_DIR}/' in dst.replace(os.sep, '/'):
                    vf = mod.get_file('Sound/Resource/PlayerVoice.bars')
                    if vf is not None:
                        vd = os.path.join(out, LINK_DIR, 'Sound', 'Resource')
                        os.makedirs(vd, exist_ok=True)
                        with open_new(os.path.join(vd, 'PlayerVoice.bars')) as vh:
                            vh.write(bytes(vf.data))
                        # (PR #50, ryanharbaoui24-svg) listed, so the next build removes it: a look without a voice
                        # bank must not keep the previous look's voices
                        with open(os.path.join(out, LINK_LIST), 'a', encoding='utf-8') as lf:
                            lf.write(f'{LINK_DIR}/Sound/Resource/PlayerVoice.bars\n')
                continue
            if src[0] == 'plain':  # ('plain', mods' pack, rel): the mods' pack with the game's look files
                w = oead.SarcWriter.from_sarc(oead.Sarc(open(src[1], 'rb').read()))
                for name, data in PACK_LOOKS[src[2]].items():
                    w.files[name] = data
                with open_new(dst) as f:
                    f.write(bytes(w.write()[1]))
                copied += 1
                continue
            if src[0] == 'glider':  # ('glider', raw, its texture file, prefix): Item_Parastole<tag> copy
                if not look_copy(src[1], dst, src[3], src[2]):
                    print(f'warning: {rel}: inner glider name not renamed')
                copied += 1
                continue
            if src[0] == 'anim':  # ('anim', raw_bytes, new_name): per-look Player_Animation copy
                if not anim_copy(src[1], dst, src[2], keep_disabled=keep_disabled_clips() and src[2] != 'PlayerVAnimation'):
                    print(f'warning: {rel}: inner animation name not renamed')
                copied += 1
                continue
        if (rel.startswith(('Model/CoopV_', 'Model/CoopM_', 'Model/LnkV.', 'Model/LnkM.')) or
                rel.startswith((f'Model/{LINK_M_PREFIX}', f'Model/{LINK_LNK_M}.'))):  # (inner name renamed)
            tex = srcs.get(rel[:-len('.sbfres')].removesuffix('.Tex') + '.Tex.sbfres')  # (its own texture file)
            is_m = rel[6:].startswith(LINK_M_PREFIX) or rel[6:].startswith(LINK_LNK_M)
            if not look_copy(src, dst, LINK_M_PREFIX if is_m else 'CoopV_', tex, extra_m if is_m else extra_v):
                print(f'warning: {rel}: inner model name not renamed')
            copied += 1
            continue
        if rel.endswith('.sbactorpack') and PATCHPACK:
            merged = _patch_actorpack(src, rel)
            # (2026-12-03 DEEPMERGE) the package's parameter patches for this pack (Linkle's armor cloth/physics: BNP
            # keeps them in logs/deepmerge.aamp, never in the pack); keyed by the pack's game path
            dm_key = 'Actor/Pack/' + rel.rsplit('/', 1)[-1]
            if DEEPMERGE and any(k[0] == dm_key for k in DEEPMERGE):
                base_raw = merged if merged is not None else (
                    bytes(src) if isinstance(src, (bytes, bytearray)) else open(src, 'rb').read())
                m2, done = apply_deepmerge_sarc(base_raw, DEEPMERGE, (dm_key,))
                if m2 is not None:
                    merged = m2
                    for n, size, old in done:
                        prev = DEEPMERGE_DONE.get(n)
                        DEEPMERGE_DONE[n] = (max(size, prev[0]) if prev else size, old)
            if merged is not None:
                with open_new(dst) as f:
                    f.write(merged)
                copied += 1
                continue
        is_model = rel.endswith('.sbfres') and not rel.endswith('.Tex.sbfres') and '/Model/' in '/' + rel
        if isinstance(src, (bytes, bytearray)):  # (2026-12-01) a model the game keeps inside a pack (bytes)
            fixed = sampler_fixed_file(bytes(src), rel) if is_model else None
            with open_new(dst) as f:
                f.write(fixed or bytes(src))
            copied += 1
            continue
        if is_model and isinstance(src, str):  # (#53) a mod model whose materials point at samplers they lack
            fixed = sampler_fixed_file(open(src, 'rb').read(), rel)
            if fixed is not None:
                with open_new(dst) as f:
                    f.write(fixed)
                copied += 1
                continue
        if rel == f'{LINK_DIR}/Model/Player_Animation.sbfres' and not isinstance(src, tuple):  # (a loose look animation)
            with open_new(dst) as f:
                raw = open(src, 'rb').read()
                f.write(raw if keep_disabled_clips() else enable_disabled_clips(raw))
            copied += 1
            continue
        try:
            os.link(src, dst)
            linked += 1
        except OSError:
            shutil.copy2(src, dst)
            copied += 1
    return linked, copied, kept


DYE_LIST = 'coop_dye_files.txt'  # (the files armor_dye_files / look_dye_models wrote, removed before each build)
DYE_ARMOR_RE = re.compile(r'^(Armor|Coop[A-Z]+)_(\d+)$')


def dye_switches(args):
    """(twilight, all): the Twilight set's dye data (2026-12-04; off: --no-twilight-dye or
    SAVAGEWIND_COOP_TWILIGHTDYE=0) and every other undyeable armor's (2026-12-05; off: --no-all-dye or
    SAVAGEWIND_COOP_ALLDYE=0)."""
    twilight = not (args.no_twilight_dye or os.environ.get('SAVAGEWIND_COOP_TWILIGHTDYE') == '0')
    alldye = not (args.no_all_dye or os.environ.get('SAVAGEWIND_COOP_ALLDYE') == '0')
    return twilight, alldye


def dye_wanted(stem, twilight, alldye):
    """Whether the model <stem> (Armor_NNN, Coop<tag>_NNN) is one to give dye data."""
    m = DYE_ARMOR_RE.match(stem)
    if not m:
        return False
    return twilight if m.group(2) == '210' else alldye


def _dye_list_add(paths):
    lst = os.path.join(OUT, DYE_LIST)
    with open(lst, 'a') as f:
        for p in paths:
            f.write(os.path.relpath(p, OUT).replace(os.sep, '/') + '\n')


def armor_dye_files(args):
    """(2026-12-04, twilight dye; 2026-12-05 all-dye: every undyeable armor, on every character look) An armor the game cannot dye (no *_ftp material animations: the Twilight
    set, the amiibo/DLC sets, the Champion's Tunic, masks...) could only get a cloth tint that multiplies its colour
    (muddy). Give its model the game's kind of dye data (armor_dye.py: Head/Upper/Lower_ftp animations + 15 recoloured
    copies of each part's cloth albedo in its .Tex; the cloth is found per texture, a part with no clear cloth is left
    alone) so runtime/coop/avatar.inc armor_native_dye dyes it like any dyeable armor. Built from the player's own
    files, never when a world mod replaces the model or its .Tex (the mod's wins then, as before). Off: see
    dye_switches (the runtime then cloth-tints those sets as before)."""
    lst = os.path.join(OUT, DYE_LIST)
    if os.path.isfile(lst):  # (an earlier build's files go first: switched off, or a mod now replaces them)
        for rel in open(lst).read().split():
            p = os.path.join(OUT, *rel.split('/'))
            if os.path.isfile(p):
                os.remove(p)
        os.remove(lst)
    twilight, alldye = dye_switches(args)
    if not twilight and not alldye:
        print('dye: dye data for undyeable armors off')
        return
    import struct
    import time
    import armor_dye
    t0 = time.time()
    mdir = os.path.join(GAME, 'Model')
    stems = sorted(f[:-7] for f in os.listdir(mdir) if f.endswith('.sbfres') and not f.endswith('.Tex.sbfres')
                   and dye_wanted(f[:-7], twilight, alldye))
    done, skipped, paths, parts_of = [], [], [], {}
    for stem in stems:
        model = game_file('Model', stem + '.sbfres')
        tex = game_file('Model', stem + '.Tex.sbfres')
        game = os.path.join(mdir, stem + '.sbfres')
        if os.path.normcase(model) != os.path.normcase(game) or os.path.normcase(tex) != os.path.normcase(game[:-7] + '.Tex.sbfres'):
            print(f'dye: {stem} comes from a mod; left as it is')
            continue
        if not os.path.isfile(tex):
            continue
        info = {}
        try:
            paths += armor_dye.build(model, tex, OUT, armor=stem, info=info)
        except ValueError as e:
            if 'already has material animations' not in str(e):  # (the game's dyeable armors: nothing to do)
                skipped.append(stem)
                if 'no cloth found' not in str(e):
                    print(f'dye: WARNING: {stem} dye data not built ({e}); the set keeps its cloth tint')
            continue
        except (KeyError, IndexError, struct.error, RuntimeError, OSError) as e:
            print(f'dye: WARNING: {stem} dye data not built ({e}); the set keeps its cloth tint')
            skipped.append(stem)
            continue
        done.append(stem)
        parts_of[stem] = info.get('parts', [])
    paths += armor_dye_actors(parts_of)
    _dye_list_add(paths)
    print(f'dye: {len(done)} undyeable armor models given dye data ({", ".join(done)}); no clear cloth, left with '
          f'the cloth tint: {", ".join(skipped) or "none"} ({time.time() - t0:.1f} s)')


def look_dye_models(args, out):
    """(2026-12-04, twilight dye 3; 2026-12-05 all-dye) A character look brings its own copies of the armor models:
    its own Link's (coop_look*/Model/Armor_NNN.sbfres) and the partner's figures (Model/Coop<tag>_NNN.sbfres, albedos
    Coop<tag>_NNN_*). armor_dye_files only did the game's models, so give each undyeable one the same dye data,
    written as new files (armor_dye.build: temp file + replace, so a linked mod file is never changed); the look's own
    armor actor packs get the dye AS lists too. Runs before patch_look_rstb, which then sizes the bigger files. Same
    off switches as armor_dye_files."""
    twilight, alldye = dye_switches(args)
    if not twilight and not alldye:
        return
    import struct
    import time
    import armor_dye
    t0 = time.time()
    jobs = []
    for sub in sorted(os.listdir(out)) if os.path.isdir(out) else ():
        md = os.path.join(out, sub, 'Model')
        if sub.startswith('coop_look') and os.path.isdir(md):
            for f in sorted(os.listdir(md)):
                if f.endswith('.sbfres') and not f.endswith('.Tex.sbfres') and f.startswith('Armor_'):
                    jobs.append((os.path.join(out, sub), f[:-7]))
    mdir = os.path.join(out, 'Model')
    for f in sorted(os.listdir(mdir)) if os.path.isdir(mdir) else ():
        if f.startswith('Coop') and f.endswith('.sbfres') and not f.endswith('.Tex.sbfres'):
            jobs.append((out, f[:-7]))
    n_done, look_parts, root_written = 0, {}, []
    for base, armor in jobs:
        if not dye_wanted(armor, twilight, alldye):
            continue
        model = os.path.join(base, 'Model', armor + '.sbfres')
        tex = os.path.join(base, 'Model', armor + '.Tex.sbfres')
        if not (os.path.isfile(model) and os.path.isfile(tex)):
            continue
        where = os.path.relpath(model, out).replace(os.sep, '/')
        info = {}
        try:
            armor_dye.build(model, tex, base, armor=armor, log=lambda s: print(f'{s} ({where})'), info=info)
        except ValueError as e:
            if 'already has material animations' in str(e) and base != out and info.get('parts'):
                look_parts.setdefault(base, {})[armor] = info['parts']  # (built before, or the mod's own dye anims)
            elif 'already has material animations' not in str(e) and 'no cloth found' not in str(e):
                print(f'dye: WARNING: {where} dye data not built ({e}); it keeps its cloth tint')
            continue
        except (KeyError, IndexError, struct.error, RuntimeError, OSError) as e:
            print(f'dye: WARNING: {where} dye data not built ({e}); it keeps its cloth tint')
            continue
        n_done += 1
        if base != out:  # (the look's own Link: its armor actors need animation slots for the dye)
            look_parts.setdefault(base, {})[armor] = info.get('parts', [])
    for base, parts_of in look_parts.items():
        armor_dye_actors(parts_of, pack_dir=os.path.join(base, 'Actor', 'Pack'))
        # (the look's Link may use the game's pack of that armor, which may not be patched yet: the game's model had no
        # clear cloth. A slot without dye anims is harmless: the runtime then cloth-tints as before.)
        root_written += armor_dye_actors(parts_of, skip_done=True)
    _dye_list_add(root_written)
    print(f'dye: looks: {n_done} model copies given dye data ({time.time() - t0:.1f} s)')


_ARMOR_ACTORS = []  # (cache) [(actor name, model folder, part, ASUser)] of the game's Armor_* actor packs

# The animation-slot lists a part gets when its ASUser is Dummy (no slots: the dye anims could not play): names the game
# already has, so their table entries exist. Head/Lower: the dyeable Hylian hood's/trousers'; Upper: the Twilight
# tunic's (Upper_SkinColorOnly, which already took the Twilight dye).
DYE_AS_DONORS = {'Head': ('Armor_001_Head', 'Head_ColorChangeOnly'),
                 'Lower': ('Armor_001_Lower', 'Lower_ColorChangeOnly'),
                 'Upper': ('Armor_210_Upper', 'Upper_SkinColorOnly')}


def _armor_actors():
    if _ARMOR_ACTORS:
        return _ARMOR_ACTORS
    import armor_dye
    pdir = os.path.join(GAME, 'Actor', 'Pack')
    for f in sorted(os.listdir(pdir)):
        if not (f.startswith('Armor_') and f.endswith('.sbactorpack')) or f.startswith('Armor_Default'):
            continue
        name = f[:-len('.sbactorpack')]
        m = armor_dye.PART_RE.search(name)
        if not m:
            continue
        try:
            pack = oead.Sarc(unyaz(open(os.path.join(pdir, f), 'rb').read()))
            t = aamp(pack, f'Actor/ActorLink/{name}.bxml').objects['LinkTarget']
            mu = str(t.params['ModelUser'].v)
            ml = aamp(pack, f'Actor/ModelList/{mu}.bmodellist')
            folder = str(ml.lists['ModelData'].lists['ModelData_0'].objects['Base'].params['Folder'].v)
        except (OSError, KeyError, AttributeError, RuntimeError, ValueError):
            continue
        _ARMOR_ACTORS.append((name, folder, m.group(1), str(t.params['ASUser'].v)))
    return _ARMOR_ACTORS


def _dye_donor(part):
    actor, aslist = DYE_AS_DONORS[part]
    dpack = oead.Sarc(unyaz(open(game_file('Actor', 'Pack', actor + '.sbactorpack'), 'rb').read()))
    files = {f.name: bytes(f.data) for f in dpack.get_files()
             if f.name == f'Actor/ASList/{aslist}.baslist' or f.name.startswith('Actor/AS/')}
    return aslist, files


def armor_dye_actors(parts_of, pack_dir=None, skip_done=False):
    """(2026-12-04, twilight dye 2; 2026-12-05 every armor) A model's animation slots come from its actor's AS list:
    many undyeable armors' parts have none (ASUser Dummy), so their dye animations had no slot to play in (0 slots,
    runtime log) and kept the cloth tint. Give every actor of a dyed model folder (all upgrade levels) whose part got
    a dye animation the donor list of DYE_AS_DONORS, only when its ASUser is still Dummy. parts_of: {model folder
    (Armor_NNN): [parts]}. pack_dir: a look's own Actor/Pack (only the packs it has; otherwise the game's packs, written
    to the overlay). Returns the written paths."""
    written, donors = [], {}
    for name, folder, part, asuser in _armor_actors():
        if part not in parts_of.get(folder, ()) or asuser != 'Dummy':
            continue
        if pack_dir:
            src = dst = os.path.join(pack_dir, name + '.sbactorpack')
            if not os.path.isfile(src):
                continue
        else:
            src = game_file('Actor', 'Pack', name + '.sbactorpack')
            dst = os.path.join(OUT, 'Actor', 'Pack', name + '.sbactorpack')
            if os.path.normcase(src) != os.path.normcase(os.path.join(GAME, 'Actor', 'Pack', name + '.sbactorpack')):
                print(f'dye: {name} comes from a mod; its actor left as it is')
                continue
            if skip_done and os.path.isfile(dst):
                continue
        try:
            if part not in donors:
                donors[part] = _dye_donor(part)
            aslist, files = donors[part]
            raw = open(src, 'rb').read()
            pack = oead.Sarc(unyaz(raw))
            link_rel = f'Actor/ActorLink/{name}.bxml'
            link = aamp(pack, link_rel)
            t = link.objects['LinkTarget']
            if str(t.params['ASUser'].v) != 'Dummy':
                continue
            w = oead.SarcWriter.from_sarc(pack)
            for rel, data in files.items():
                w.files[rel] = data
            setp(t, 'ASUser', aslist)
            w.files[link_rel] = link.to_binary()
            out = bytes(w.write()[1])
            if raw[:4] == b'Yaz0':
                out = bytes(oead.yaz0.compress(out))
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open_new(dst + '.tmp') as f:  # (temp + replace: a look's pack may be a link to the mod's file)
                f.write(out)
            os.replace(dst + '.tmp', dst)
            written.append(dst)
        except (OSError, KeyError, AttributeError, RuntimeError, ValueError) as e:
            print(f'dye: WARNING: {name} actor not given a dye list ({e}); it keeps the cloth tint')
    if written:
        print(f'dye: {len(written)} armor actors given dye AS lists' + (f' in {pack_dir}' if pack_dir else ''))
    return written


def _rstb_plain_name(name, data):
    """The table's name of a file: Yaz0 files drop the 's' of their extension (X.sbactorpack -> X.bactorpack)."""
    dot = name.rfind('.')
    if data[:4] == b'Yaz0' and dot >= 0 and name[dot + 1:dot + 2] == 's':
        return name[:dot + 1] + name[dot + 2:]
    return name


def merged_rstb_wants(out, want):
    """(MERGEDRSTB, see MERGED_RSTB_SRC) When look files came from SWMM's merged overlay: every file of the look
    folders - loose, inside their packs, and inside packs in packs (TitleBG.pack's GameROMPlayer) - gets SWMM's merged
    table entry when that is larger. Grows `want`; returns the names it set (they may be added to the table)."""
    import struct
    import zlib
    src = MERGED_RSTB_SRC
    if not src or os.environ.get('SAVAGEWIND_COOP_MERGEDRSTB') == '0':
        return set()
    p = os.path.join(src, 'System', 'Resource', 'ResourceSizeTable.product.srsizetable')
    try:
        t = unyaz(open(p, 'rb').read())
    except (OSError, RuntimeError):
        print(f'look RSTB: SWMM merged table not readable ({p})')
        return set()
    if t[:4] != b'RSTB':
        return set()
    ncrc, nname = struct.unpack_from('<II', t, 4)
    by_crc = {struct.unpack_from('<I', t, 12 + i * 8)[0]: struct.unpack_from('<I', t, 16 + i * 8)[0]
              for i in range(ncrc)}
    by_name = {}
    off = 12 + ncrc * 8
    for i in range(nname):
        rec = off + i * 132
        by_name[bytes(t[rec:rec + 128]).split(b'\x00')[0].decode('utf-8', 'replace')] = \
            struct.unpack_from('<I', t, rec + 128)[0]
    def merged_size(name):
        v = by_name.get(name)
        return v if v is not None else by_crc.get(zlib.crc32(name.encode()) & 0xffffffff)
    names = set()
    def note(name, data, depth):
        nm = _rstb_plain_name(name, data)
        m = merged_size(nm)
        if m:
            want[nm] = max(want.get(nm, 0), m)
            names.add(nm)
        if depth < 2 and nm.endswith(('.pack', '.bactorpack')):
            try:
                s = oead.Sarc(unyaz(data))
            except (RuntimeError, ValueError):
                return
            for f in s.get_files():
                note(f.name, bytes(f.data), depth + 1)
    for sub in sorted(os.listdir(out)):
        dd = os.path.join(out, sub)
        if not sub.startswith('coop_look') or not os.path.isdir(dd):
            continue
        for root, _dirs, files in os.walk(dd):
            for f in files:
                fp = os.path.join(root, f)
                rel = os.path.relpath(fp, dd).replace(os.sep, '/')
                try:
                    data = open(fp, 'rb').read()
                except OSError:
                    continue
                note(rel, data, 0)
    for rel, fp in MERGED_WORLD_FILES:  # (OPTMERGED: an option's world packs taken from the merged overlay)
        try:
            note(rel, open(fp, 'rb').read(), 0)
        except OSError:
            pass
    print(f'look RSTB: {len(names)} entries from SWMM\'s merged table for the look files it converted')
    return names


def patch_look_rstb(out):
    """(2026-11-30) The game sizes each model's loader heap from its ResourceSizeTable entry, and a model *inside a
    pack* keeps the game's entry: a mod's bigger model (Zelda's Ballad Link, 523,592 B against Link's 465,792 B and an
    entry of 733,856 B) then fails inside the loader (`c0000005` write at 0, a 96 KB node that got NULL). Grow the
    entry of every model in the overlay's packs to its loaded size + LOOK_RSTB_KB, and serve the patched table from the
    overlay (fs.c reads the overlay's own table and stops rebuilding those entries)."""
    import struct
    import zlib
    rstb_rel = 'System/Resource/ResourceSizeTable.product.srsizetable'
    game = os.path.join(GAME, rstb_rel)
    if not os.path.isfile(game) or not any(d.startswith('coop_look') and os.path.isdir(os.path.join(out, d))
                                           for d in (os.listdir(out) if os.path.isdir(out) else ())):
        return
    raw = open(game, 'rb').read()
    align = struct.unpack_from('>I', raw, 8)[0] if raw[:4] == b'Yaz0' else 0x80
    d = bytearray(oead.yaz0.decompress(raw) if raw[:4] == b'Yaz0' else raw)
    if d[:4] != b'RSTB':
        return
    ncrc, nname = struct.unpack_from('<II', d, 4)
    name_off = 12 + ncrc * 8
    crcs = [struct.unpack_from('<I', d, 12 + i * 8)[0] for i in range(ncrc)]
    # (RSTBBASE, 2026-12-15, discussion 15 xmysteriio: with 0.6.5 Second Wind alone crashed a few seconds after start)
    # This table is written over the one the mod layer copied in (SWMM's merged one: it sizes the mods' files inside
    # the game's packs, e.g. Bootup.pack, and their new files). Built on the game's table alone, those got the game's
    # sizes or none. Now every entry is the larger of the game's and the mods' (never smaller than the game's: #31,
    # a Link player loads the game's file), and the mods' new entries are kept. SAVAGEWIND_COOP_RSTBBASE=0: off.
    base_grown, base_adds = 0, {}
    # (WORLDPACKS) beside a character look the world packs come from SWMM's merged overlay: its table too
    mod_tables = [game_file(*rstb_rel.split('/'))] + [os.path.join(d, *rstb_rel.split('/')) for d in WORLD_PACKS]
    seen_t = {os.path.normcase(game)}
    for mod_t in mod_tables:
        if (os.environ.get('SAVAGEWIND_COOP_RSTBBASE') == '0' or os.path.normcase(mod_t) in seen_t
                or not os.path.isfile(mod_t)):
            continue
        seen_t.add(os.path.normcase(mod_t))
        try:
            mt = unyaz(open(mod_t, 'rb').read())
        except (OSError, RuntimeError):
            mt = b''
        if mt[:4] == b'RSTB':
            mncrc, mnname = struct.unpack_from('<II', mt, 4)
            at = {c: i for i, c in enumerate(crcs)}
            for i in range(mncrc):
                c, v = struct.unpack_from('<II', mt, 12 + i * 8)
                k = at.get(c)
                if k is None:
                    base_adds[c] = v
                elif struct.unpack_from('<I', d, 16 + k * 8)[0] < v:
                    struct.pack_into('<I', d, 16 + k * 8, v)
                    base_grown += 1
            gnames = {bytes(d[name_off + i * 132:name_off + i * 132 + 128]).split(b'\x00')[0]: name_off + i * 132 + 128
                      for i in range(nname)}
            for i in range(mnname):
                rec = 12 + mncrc * 8 + i * 132
                nm = bytes(mt[rec:rec + 128]).split(b'\x00')[0]
                v, = struct.unpack_from('<I', mt, rec + 128)
                o = gnames.get(nm)
                if o is not None and struct.unpack_from('<I', d, o)[0] < v:
                    struct.pack_into('<I', d, o, v)
                    base_grown += 1
            print(f'look RSTB: on the game\'s table plus the mods\' ({mod_t}): {base_grown} entries larger, '
                  f'{len(base_adds)} new')
    def entry(name):
        for i in range(nname):
            rec = name_off + i * 132
            if bytes(d[rec:rec + 128]).split(b'\x00')[0] == name.encode():
                return rec + 128
        crc = zlib.crc32(name.encode()) & 0xffffffff
        lo, hi = 0, ncrc
        while lo < hi:
            mid = (lo + hi) // 2
            c = crcs[mid]
            if c == crc:
                return 12 + mid * 8 + 4
            if c < crc:
                lo = mid + 1
            else:
                hi = mid
        return None
    want = {}
    look_dirs = [d for d in sorted(os.listdir(out)) if d == 'Pack' or d.startswith('coop_look')]
    for sub in look_dirs:
        dd = os.path.join(out, sub)
        if not os.path.isdir(dd):
            continue
        packs = os.path.join(dd, 'Pack') if sub != 'Pack' else dd
        # (2026-12-21, #146) a look whose mod ships no Pack folder (an armor-outfit mod with only loose armor
        # models) must still reach the loose-model walk below: this used to `continue` past it, so its models kept
        # the game's RSTB size and equipping them crashed (c0000005 write at 0x8 in the resource lookup).
        for f in (sorted(os.listdir(packs)) if os.path.isdir(packs) else ()):
            if not f.endswith('.pack'):
                continue
            try:
                s = oead.Sarc(open(os.path.join(packs, f), 'rb').read())
            except Exception:  # (#69: oead.InvalidDataError, e.g. a stub .pack)
                continue
            for n in s.get_files():
                if not n.name.endswith('.sbfres'):
                    continue
                b = bytes(n.data)
                loaded = len(unyaz(b))
                name = n.name
                dot = name.rfind('.')
                if b[:4] == b'Yaz0' and dot >= 0 and name[dot + 1:dot + 2] == 's':
                    name = name[:dot + 1] + name[dot + 2:]
                want[name] = max(want.get(name, 0), loaded + LOOK_RSTB_KB * 1024)
        # (2026-12-01) the look dirs' OWN models are loose plain-name files (Model/Armor_001.sbfres): the runtime's
        # generic growth for an overlay file (its size + 64 KB, fs.c rstb_overlay) was too small for the bigger mod
        # models, so equipping Zelda's Armor_001 crashed (c0000005 write at 0x8; Linkle's smaller one fit). Grow
        # those entries the same way (the runtime keeps the larger of the two), under both names the table may use.
        for root, _dirs, files in os.walk(dd):
            for f in files:
                if not f.endswith(('.sbfres', '.bfres')):
                    continue
                p = os.path.join(root, f)
                rel = os.path.relpath(p, dd).replace(os.sep, '/')
                try:
                    loaded = len(unyaz(open(p, 'rb').read()))
                except (OSError, RuntimeError):
                    continue
                need = loaded + LOOK_RSTB_KB * 1024
                for name in (rel, rel.replace('.sbfres', '.bfres'), rel.replace('.bfres', '.sbfres')):
                    if entry(name) is not None:
                        want[name] = max(want.get(name, 0), need)
    # (2026-12-01, za2) a look that keeps its own GameROMPlayer + extra animation sets: every file it changes or adds
    # gets the mod's own table entry (or an estimate). With the game's entries its bigger AS files (Player_Wait.bas...)
    # did not fit their parse heap: the load failed and the game sat on the loading screen for ever.
    def game_entry(name):
        off = entry(name)
        return struct.unpack_from('<I', d, off)[0] if off is not None else None
    sets_want = {}
    for sets in ANIM_SETS_ALL:
        for name, need in anim_set_sizes(sets, game_player_pack(), game_entry).items():
            sets_want[name] = max(sets_want.get(name, 0), need)
    for name, need in sets_want.items():
        want[name] = max(want.get(name, 0), need)
    # (2026-12-03) a look's completed GameROMPlayer (GP_PATCH): the pack itself and each file the mod changes. The
    # game's pack entry had ~0.5 KB to spare, so Linkle's bigger Link.hkcl crashed the boot. A changed file gets the
    # game's own entry scaled by its size (an hkcl's entry is ~2x the file), at least size + LOOK_RSTB_KB.
    for gpp in GP_PATCHES_ALL:
        want[GP_REL.replace('.sbactorpack', '.bactorpack')] = max(
            want.get(GP_REL.replace('.sbactorpack', '.bactorpack'), 0), gpp['gp_size'] + LOOK_RSTB_KB * 1024)
        for name, (size, game_size) in gpp['files'].items():
            ge = game_entry(name) or 0
            # (2026-12-08, discussion 15: Zelda's Ballad "Replacement Animations" option) its 6 animation files
            # (Actor/AS/*.bas, Actor/ASList/Player.baslist) are about the game's size, but each got +2 MB here: the
            # world never loaded (stuck loading, no crash). Those parameter files get the game's entry scaled by
            # their size (at least + 64 KB); the + LOOK_RSTB_KB room stays for models and cloth.
            floor = size + (64 if name.startswith(('Actor/AS/', 'Actor/ASList/')) else LOOK_RSTB_KB) * 1024
            need = max(floor, ge * size // game_size + 4096 if game_size else 0)
            want[name] = max(want.get(name, 0), need)
    # (2026-12-04, GitHub #45) the look's own actor packs (coop_look*/Actor/Pack/Armor_*.sbactorpack): a file inside
    # one that is bigger than the game's own file of that name (Linkle's Climbing Headgear cloth
    # Physics/Cloth/Armor_014/Armor_014_Head.hkcl: 56,704 B against 39,600 B, entry 80,600 B) kept the game's entry,
    # so its parse heap could not even hold a copy of the file: equipping it crashed (c0000005 write at 0,
    # FUN_71015795e8). The game's entry scaled by the growth (SWMM+'s merged table: 119,840 B), at least size + 64 KB.
    game_inner = {}
    for sub in sorted(os.listdir(out)):
        packs = os.path.join(out, sub, 'Actor', 'Pack')
        if not sub.startswith('coop_look') or not os.path.isdir(packs):
            continue
        for f in sorted(os.listdir(packs)):
            gp = os.path.join(GAME, 'Actor', 'Pack', f)
            if not f.endswith('.sbactorpack') or not os.path.isfile(gp):
                continue
            try:
                mine = oead.Sarc(unyaz(open(os.path.join(packs, f), 'rb').read()))
                if f not in game_inner:
                    game_inner[f] = {n.name: len(unyaz(bytes(n.data)))
                                     for n in oead.Sarc(unyaz(open(gp, 'rb').read())).get_files()}
            except (OSError, RuntimeError, ValueError):
                continue
            theirs = game_inner[f]
            for n in mine.get_files():
                size, game_size = len(unyaz(bytes(n.data))), theirs.get(n.name, 0)
                # (#77, 2026-12-07) a file the game's pack of that name lacks: Linkle's Phantom Ganon Skull
                # (Armor_180_Head) carries the Climbing Headgear cloth Physics/Cloth/Armor_053/Armor_053_Head.hkcl
                # (72,368 B; the game's, in Armor_053_Head, is 71,088 B), so it was skipped and equipping crashed
                # (write at 0, the same frames as #45). Its game size is taken from the pack named after the file.
                if not game_size:
                    own = os.path.splitext(os.path.basename(n.name))[0] + '.sbactorpack'
                    op = os.path.join(GAME, 'Actor', 'Pack', own)
                    if own != f and os.path.isfile(op):
                        if own not in game_inner:
                            try:
                                game_inner[own] = {x.name: len(unyaz(bytes(x.data)))
                                                   for x in oead.Sarc(unyaz(open(op, 'rb').read())).get_files()}
                            except (OSError, RuntimeError, ValueError):
                                game_inner[own] = {}
                        game_size = game_inner[own].get(n.name, 0)
                ge = game_entry(n.name)
                if ge and not game_size and os.environ.get('SAVAGEWIND_COOP_INNERRSTB') != '0':
                    # (2026-12-08, discussion 15) the game's copy is in a pack of another name (Zelda's Ballad's hair
                    # cloth Physics/Cloth/Npc_Zelda_Miko/Npc_Zelda_Miko.hkcl: 77,392 B in every look pack, the game's
                    # 75,472 B in Dm_Npc_Zelda_Sibyl, entry 152,184 B; a cloth needs ~2x its size): it crashed every
                    # boot (write at 0, 77,392 B copy). Room for the file once more (cloth: 2x + 64 KB).
                    need = ge + size
                    if n.name.endswith('.hkcl'):
                        need = max(need, 2 * size + 64 * 1024)
                    want[n.name] = max(want.get(n.name, 0), need)
                    continue
                if not ge or not game_size or size <= game_size:
                    continue
                want[n.name] = max(want.get(n.name, 0), ge * size // game_size + 4096, size + 64 * 1024)
    # (2026-12-08, discussion 15: Zelda's Ballad Standalone Port 1.2 crashed every boot, c0000005 write at 0 in
    # FUN_71015795e8 copying 77,392 B, her hair cloth Npc_Zelda_Miko.hkcl, right after Armor_Default_Upper/Lower) The
    # look's actor packs themselves are far bigger than the game's (her hair cloth + support bones in each: Armor_088_Lower
    # 111,112 B against 5,040 B) but kept the game's pack entry (5,568 B): the pack's heap could not hold its files. SWMM's
    # merged table grows them (122,944 B; 0.5.7's MERGEDRSTB only helped SWMM-packed mods). Each look pack's entry: its
    # size + the game's spare room + 32 KB. SAVAGEWIND_COOP_PACKRSTB=0: off.
    if os.environ.get('SAVAGEWIND_COOP_PACKRSTB') != '0':
        for sub in sorted(os.listdir(out)):
            packs = os.path.join(out, sub, 'Actor', 'Pack')
            if not sub.startswith('coop_look') or not os.path.isdir(packs):
                continue
            for f in sorted(os.listdir(packs)):
                gp = os.path.join(GAME, 'Actor', 'Pack', f)
                if not f.endswith('.sbactorpack') or not os.path.isfile(gp):
                    continue
                pname = 'Actor/Pack/' + f[:-len('.sbactorpack')] + '.bactorpack'
                ge = game_entry(pname)
                try:
                    size = len(unyaz(open(os.path.join(packs, f), 'rb').read()))
                    game_size = len(unyaz(open(gp, 'rb').read()))
                except (OSError, RuntimeError, ValueError):
                    continue
                if not ge or size <= game_size:
                    continue
                want[pname] = max(want.get(pname, 0), size + max(ge - game_size, 0) + 32 * 1024)
    # (DEEPMERGE) each patched parameter file (cloth/physics entries added): the game's entry scaled by its growth
    for name, (size, game_size) in DEEPMERGE_DONE.items():
        ge = game_entry(name) or 0
        if size > game_size and ge:
            want[name] = max(want.get(name, 0), ge * size // max(game_size, 1) + 4096)
    merged_names = merged_rstb_wants(out, want)
    for name, need in OPTION_NEW_MODELS.items():  # (OPTMODELS: the options' new models)
        want[name] = max(want.get(name, 0), need)
    # (2026-12-08, discussion 15: Zelda's Ballad Standalone Port 1.2 crashed every boot, write at 0 after the default
    # armor packs) the partner avatar's hair puppet carries the look's hair cloth under its own path
    # (Physics/Cloth/CoopM_Default/Npc_Zelda_Miko.hkcl, issue #30), which had NO table entry: the game's guess held the
    # Switch port's 75,472 B file but not this port's 77,392 B one. Each gets ~2x its size, as the game's cloth entries
    # (Npc_Zelda_Miko: 152,184 B for 77,392 B). SAVAGEWIND_COOP_HAIRRSTB=0: off.
    hair_cloth = {}
    if os.environ.get('SAVAGEWIND_COOP_HAIRRSTB') != '0':
        packs = os.path.join(out, 'Actor', 'Pack')
        for f in (sorted(os.listdir(packs)) if os.path.isdir(packs) else ()):
            if not (f.startswith('Dm_Coop') and f.endswith('_Armor_Default_Head.sbactorpack')):
                continue
            try:
                for n in oead.Sarc(unyaz(open(os.path.join(packs, f), 'rb').read())).get_files():
                    if re.match(r'Physics/Cloth/Coop[^/]*_Default/[^/]+\.hkcl$', n.name):
                        need = 2 * len(unyaz(bytes(n.data))) + 64 * 1024
                        hair_cloth[n.name] = max(hair_cloth.get(n.name, 0), need)
            except (OSError, RuntimeError, ValueError):
                continue
    for name, need in hair_cloth.items():
        want[name] = max(want.get(name, 0), need)
    grown = 0
    adds = {}
    skipped_game = []
    for name, need in sorted(want.items()):
        off = entry(name)
        if off is None:
            if (name in sets_want or name in merged_names or name in OPTION_NEW_MODELS or name in hair_cloth) and need:  # (a file the game has no entry for: added)
                # (2026-12-08, #31: every Link player crashed on the title screen with Linkle installed, read at 0x38
                # loading Model/Link.Tex) the table is shared by every look, but a player of another look loads the
                # GAME's file. SWMM's merged table sized Pack/TitleBG.pack for Linkle's (145,674,912) and the game's
                # is 147,229,198 B: it no longer fit. The game has no entry for its own loose files (the loader takes
                # the file's size), so none is added for them; a compressed one gets at least the game's size.
                # SAVAGEWIND_COOP_GAMESIZE=0: off.
                if os.environ.get('SAVAGEWIND_COOP_GAMESIZE') != '0':
                    gp = os.path.join(GAME, *name.split('/'))
                    if os.path.isfile(gp):
                        skipped_game.append(name)
                        continue
                    head, ext = os.path.splitext(gp)
                    gs = head + '.s' + ext[1:]
                    if ext and os.path.isfile(gs):
                        with open(gs, 'rb') as fh:
                            h = fh.read(8)
                        if h[:4] == b'Yaz0':
                            need = max(need, struct.unpack_from('>I', h, 4)[0] + 64 * 1024)
                adds[zlib.crc32(name.encode()) & 0xffffffff] = need
            continue
        have, = struct.unpack_from('<I', d, off)
        if have < need:
            struct.pack_into('<I', d, off, need)
            grown += 1
    if base_adds and os.environ.get('SAVAGEWIND_COOP_GAMESIZE') != '0':
        # (RSTBBASE + #31 GAMESIZE) the mods' table has entries for files the game has loose (Pack/TitleBG.pack:
        # SWMM sized it for the merged pack; a player who loads another copy of it, the game's or the overlay's own
        # world pack, crashed on the title screen). The game has none for them (the loader takes the file's size):
        # those are not taken over.
        loose = set()
        for root, _dirs, files in os.walk(GAME):
            for f in files:
                rel = os.path.relpath(os.path.join(root, f), GAME).replace(os.sep, '/')
                loose.add(zlib.crc32(rel.encode()) & 0xffffffff)
                if rel.endswith(tuple('.s' + e for e in ('pack', 'bfres', 'sarc'))) or re.search(r'\.s\w+$', rel):
                    plain = re.sub(r'\.s(\w+)$', r'.\1', rel)
                    loose.add(zlib.crc32(plain.encode()) & 0xffffffff)
        n0 = len(base_adds)
        base_adds = {c: v for c, v in base_adds.items() if c not in loose}
        if n0 != len(base_adds):
            print(f'look RSTB: {n0 - len(base_adds)} mods\' entries for files the game has loose not taken over')
    for c, v in base_adds.items():  # (RSTBBASE)
        adds[c] = max(adds.get(c, 0), v)
    grown += base_grown
    if adds:
        table = {struct.unpack_from('<I', d, 12 + i * 8)[0]: struct.unpack_from('<I', d, 16 + i * 8)[0]
                 for i in range(ncrc)}
        for c, v in adds.items():
            table[c] = max(table.get(c, 0), v)
        body = b''.join(struct.pack('<II', c, table[c]) for c in sorted(table))
    if skipped_game:
        print(f'look RSTB: {len(skipped_game)} file(s) the game has loose keep no entry (players of other looks load '
              f'the game\'s): ' + ', '.join(skipped_game[:5]) + (' ...' if len(skipped_game) > 5 else ''))
    if adds:
        d = bytearray(d[:4] + struct.pack('<II', len(table), nname) + body + bytes(d[name_off:]))
    if not grown and not adds:
        return
    dst = os.path.join(out, rstb_rel)
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    open_new(dst).write(bytes(oead.yaz0.compress(bytes(d), data_alignment=align, level=6)))
    print(f'look RSTB: {grown} entries grown, {len(adds)} added for the mods\' files (room the loader needs beside the file)')
    if sets_want:
        print(f'look RSTB: animation sets: {len(sets_want)} entries ({", ".join(sorted(sets_want)[:8])}...)')


def main():
    global GAME, OUT, MOD_LAYERS, AVATAR_PHYSICS, HORSE_BODY_PHYSICS
    global LOOK, PACK_LOOKS, PACK_MODELS, MOD_PLAYER_ANIM
    global LINK_DIR, LINK_M_PREFIX, LINK_LNK_M, LINK_K, LINK_LIST
    t0 = time.time()  # (STALEFIG: figure packs older than this build are another look's leftovers)
    ap = argparse.ArgumentParser()
    ap.add_argument('--play', action='store_true')
    ap.add_argument('--game', default=GAME)
    ap.add_argument('--out', default=OUT)
    ap.add_argument('--mods', default='')  # (SWMM's mod folder: build on top of the mods)
    ap.add_argument('--mods-root', action='append', default=[])  # (Savage Wind 0.7.0 Mods-tab root(s): <root>/mods.txt + mods/)
    ap.add_argument('--mods-stamp', default='')  # (the launcher's fingerprint of active mods, kept for its check)
    ap.add_argument('--no-horse-cloth', action='store_true')  # (see HORSE_CLOTH)
    ap.add_argument('--no-mounts', action='store_true')  # (see MOUNTS)
    ap.add_argument('--no-hair-cloth', action='store_true')  # (see HAIR_CLOTH)
    ap.add_argument('--no-armor-cloth', action='store_true')  # (see ARMOR_CLOTH)
    ap.add_argument('--no-arm-wait', action='store_true')  # (see ARM_WAIT)
    ap.add_argument('--no-weapon-elink', action='store_true')  # (2026-11-16: weapon puppets without effect sets)
    ap.add_argument('--no-twilight-dye', action='store_true')  # (see armor_dye_files)
    ap.add_argument('--no-all-dye', action='store_true')  # (2026-12-05: only the Twilight set gets dye data; see dye_switches)
    ap.add_argument('--looks-only', action='store_true')  # (2026-11-30) take only character-look files from the mods
    ap.add_argument('--look', action='append', default=[], metavar='NAME=DIR')  # (2026-12-01) one character look per dir
    # (2026-12-01, per-mod looks) a world-only mod folder (no character look): applied in full beside the --look dirs
    ap.add_argument('--world-mod', action='append', default=[], metavar='DIR')
    # (2026-12-01) a mod folder from --mods-root / --world-mod that holds a character look becomes its OWN look
    # (named after the mod) instead of being merged; the rest stay world mods
    ap.add_argument('--split-mods', action='store_true')
    # (2026-12-02) a ticked SWMM option of the --look of that NAME (its options/<x>/.../romfs folder), laid over it in order
    ap.add_argument('--look-option', action='append', default=[], metavar='NAME=DIR')
    # (2026-12-04, #44) SWMM's merged overlay as the LAST world layer when some enabled mods had no usable package:
    # it brings those mods' files, minus every file the --look mods ship (their UI/Event files crash the boot)
    ap.add_argument('--world-fallback', action='append', default=[], metavar='DIR')
    ap.add_argument('--world-packs', action='append', default=[], metavar='DIR')  # (WORLDPACKS)
    ap.add_argument('--world-packs-own', action='append', default=[], metavar='DIR')  # (WORLDPACKS: a world mod's files)
    # (2026-12-04, #44) the mods' names for savagewind-mods.txt (the game's mod list; one per line, highest priority first)
    ap.add_argument('--mod-name', action='append', default=[], metavar='TEXT')
    # (2026-12-08) SWMM's merged overlay, read for a SWMM-packed character mod's voice / animation lists / armor packs
    ap.add_argument('--swmm-merged', default='', metavar='DIR')
    ap.add_argument('--swmm-merged-sets', default='', metavar='DIR')  # (SETSMERGEDFIRST) only for look animation sets
    args = ap.parse_args()
    global LOOKS_ONLY, _MOD_SPAN, SWMM_MERGED
    SWMM_MERGED = args.swmm_merged or None
    global SWMM_MERGED_ANY
    SWMM_MERGED_ANY = args.swmm_merged or args.swmm_merged_sets or None
    # (2026-12-01) ANY mod layer is classified: a layer with a character look gives looks only (its UI/Voice/Event must
    # never enter the overlay: c0000005 at Pack/Bootup_Graphics.pack at boot), so no launcher path can skip it.
    split_mods = bool(args.look) or args.split_mods or bool(args.mods) or bool(args.mods_root) or bool(args.world_mod)
    LOOKS_ONLY = args.looks_only or os.environ.get('SAVAGEWIND_COOP_LOOKSONLY') == '1' or split_mods
    progress(1, 'reading the game files')
    GAME, OUT = args.game, args.out
    MOD_LAYERS = []
    seen_dirs = set()
    mods_off = os.environ.get('SAVAGEWIND_COOP_MODS') == '0'
    modstab_off = os.environ.get('SAVAGEWIND_COOP_MODSTAB') == '0'
    if not mods_off and args.mods:
        if os.path.isdir(args.mods):
            norm = os.path.normcase(os.path.abspath(args.mods))
            seen_dirs.add(norm)
            MOD_LAYERS.append((args.mods, False, 'SWMM'))
        else:
            print(f'mods: WARNING: no folder {args.mods}; skipping SWMM mods')
    if not mods_off and not modstab_off:
        for mroot in args.mods_root:
            if not mroot or not os.path.isdir(mroot):
                continue
            for host_dir, skip_top, label in modstab_layers(mroot):
                norm = os.path.normcase(os.path.abspath(host_dir))
                if norm not in seen_dirs:
                    seen_dirs.add(norm)
                    MOD_LAYERS.append((host_dir, skip_top, label))
    if not mods_off:
        for wdir in args.world_mod:
            if os.path.isdir(wdir) and os.path.normcase(os.path.abspath(wdir)) not in seen_dirs:
                seen_dirs.add(os.path.normcase(os.path.abspath(wdir)))
                MOD_LAYERS.append((wdir, False, f'World:{os.path.basename(wdir.rstrip(chr(92) + "/"))}'))
    world_layers = []
    look_specs = []  # (name, dir, skip_top) one per character look
    for spec in args.look:
        name, sep, d = spec.partition('=')
        if not sep:
            d, name = name, f'Look {len(look_specs) + 1}'
        look_specs.append((name, d, False))
    look_opts = {}
    for spec in args.look_option:
        name, sep, d = spec.partition('=')
        if sep:
            look_opts.setdefault(name, []).append(d)
    for name, d, opt in [(n, d, False) for n, d, _s in look_specs] + [(n, d, True) for n, ds in look_opts.items() for d in ds]:
        conv, removed, failed = swmm_convert_look_dir(d, opt)  # (#78: SWMM's packed copy of a character mod)
        if conv or removed or failed:
            print(f'mods: look {name}: {conv} model(s) read from its SWMM package, {removed} other SWMM-packed file(s) '
                  f'not used (a look uses only its look files)' + (f', {failed} model(s) could NOT be read' if failed else ''))
    swmm_looks_from_merged(look_specs, look_opts)  # (its voice / animation lists / armor packs, with its options')
    swmm_hair_to_looks(look_specs)  # (HAIRMERGED: its own hair actor, also under another character mod)
    if look_opts and not mods_off:
        for n, d, _s in look_specs:
            if n in look_opts:
                look_option_world_layers(n, d, look_opts[n], seen_dirs)
                look_option_new_models(n, look_opts[n], seen_dirs)
    if look_opts:
        look_specs = [(n, merge_look_options(n, d, look_opts[n]) if n in look_opts and os.path.isdir(d) else d, s)
                      for n, d, s in look_specs]
    if split_mods:
        # (per-mod looks) classify every mod layer: a character look gets its own look, anything else stays a world mod
        for layer in MOD_LAYERS:
            if layer[0] and mod_looks([layer]):
                nm = layer[2].split(':', 1)[-1]
                look_specs.append((nm, layer[0], layer[1]))
                print(f'mods: {layer[2]} is a character look; made its own look')
            else:
                world_layers.append(layer)
        MOD_LAYERS = world_layers
    if not mods_off:  # (#44) the fallback layer is never classified: it holds the look mods' files too
        look_rels = set()
        for _n, d, _s in look_specs:
            look_rels |= tree_rels(d)
        for ds in look_opts.values():
            for d in ds:
                look_rels |= tree_rels(d)
        look_low = set()
        for d in [d for _n, d, _s in look_specs] + [d for ds in look_opts.values() for d in ds]:
            look_low |= look_packed_rels(d)
        if look_specs:  # (WORLDPACKS)
            WORLD_PACKS[:] = [d for d in args.world_packs if os.path.isdir(d)]
            WORLD_PACKS_LOOK_LOW.clear()
            WORLD_PACKS_LOOK_LOW.update(look_low)
            WORLD_PACKS_LOOK_LOW.update(r.lower() for r in look_rels)
            WORLD_PACKS_OWN_LOW.clear()
            for od in args.world_packs_own:
                for r in tree_rels(od):
                    r = r.split('romfs/', 1)[-1]
                    if r.startswith('aoc/') and r.count('/') > 2:
                        r = r.split('/', 2)[2]
                    WORLD_PACKS_OWN_LOW.add(re.sub(r'\.s(\w+)$', r'.\1', r).lower())
        for fdir in args.world_fallback:
            if os.path.isdir(fdir) and os.path.normcase(os.path.abspath(fdir)) not in seen_dirs:
                seen_dirs.add(os.path.normcase(os.path.abspath(fdir)))
                LAYER_EXCLUDE[fdir] = look_rels
                if not os.path.basename(fdir.rstrip('/\\')).endswith('-merged'):  # (not a world mod's own files)
                    LAYER_EXCLUDE_LOW[fdir] = look_low
                if look_specs and os.environ.get('SAVAGEWIND_COOP_FALLBACKSAFE') != '0':
                    LAYER_EXCLUDE_RE[fdir] = (FALLBACK_SHARED, [])
                MOD_LAYERS.append((fdir, True, 'SWMM merged (mods without a package)'))
                print(f'mods: SWMM merged overlay {fdir} added last for the mods without a package '
                      f'({len(look_rels)} files of the character looks left out of it, and {len(look_low)} they change '
                      f'in SWMM\'s packages)')
    if not look_specs:  # (no character look: the mods are world mods, applied in full unless --looks-only was asked)
        LOOKS_ONLY = args.looks_only or os.environ.get('SAVAGEWIND_COOP_LOOKSONLY') == '1'
    if os.path.isdir(OUT):
        removed = unlink_mods(OUT)
        if removed:
            print(f'mods: {removed} files of the earlier mods removed from the overlay')
    progress(3, 'reading the mods')
    stamp = os.path.join(OUT, 'coop_mods_stamp.txt')
    if os.path.isfile(stamp):
        os.remove(stamp)
    look_mark = os.path.join(OUT, 'coop_look.txt')
    if os.path.isfile(look_mark):
        os.remove(look_mark)
    LOOK.clear()
    LOOK_PROFILES.clear()
    if look_specs:  # (2026-12-01, multi-look) each --look NAME=DIR is one character: its own models, animation, figures
        for name, d, skip_top in look_specs:
            if not os.path.isdir(d):
                print(f'look {name}: WARNING: no folder {d}; skipped')
                continue
            LOOK.clear(), PACK_LOOKS.clear(), PACK_MODELS.clear()
            MOD_PLAYER_ANIM = None
            print(f'look {name}: reading {d}')  # (#32: where a stuck setup stopped)
            found = mod_looks([(d, skip_top, name)])
            if not found:
                print(f'look {name}: WARNING: no character look in {d}; skipped')
                continue
            k = len(LOOK_PROFILES) + 1
            # (za2) the look's own extra animation sets (Zelda's Custom_Girly_Animations*), when it has some
            # (2026-12-09, SETSFROMLOOKS) SWMM merges every mod's AS list into one GameROMPlayer, so Linkle's names
            # Zelda's Ballad & More's Custom_Girly_Animations*. Those files sit in the other look's own folder; SWMM's
            # merged overlay was only passed for a packed look, so with all three mods packaged they were found nowhere.
            # Off: SAVAGEWIND_COOP_SETSFROMLOOKS=0.
            # (SETSMERGEDFIRST) SWMM's merged copy first: the other mod's own copy differs (the user's Zelda's Ballad &
            # More Custom_Girly_Animations_R: stretched spikes on Linkle running / holding the bow; SWMM's: fine)
            set_dirs = [os.path.join(m, 'Model') for m in (SWMM_MERGED, args.swmm_merged_sets) if m]
            if os.environ.get('SAVAGEWIND_COOP_SETSFROMLOOKS') != '0':
                set_dirs += [os.path.join(od, 'Model') for _on, od, _os in look_specs if od != d]
            sets = find_anim_sets(d, game_player_pack(), log=lambda t, n=name: print(f'look {n}: {t}'),
                                   game_model_dir=os.path.join(GAME, 'Model'),
                                   extra_model_dirs=set_dirs or None)
            if sets is not None and not any(pk == sets['pack'] for pk in PACK_LOOKS):
                print(f'look {name}: its animation sets are in {sets["pack"]}, which holds no other look file; not kept')
                sets = None
            if sets is not None:
                ANIM_SETS_ALL.append(sets)
            gpp = None if sets is not None else look_gp_patch(d, name)
            if gpp is not None and not any(pk == gpp['pack'] for pk in PACK_LOOKS):
                print(f'look {name}: its GameROMPlayer is in {gpp["pack"]}, which holds no other look file; not kept')
                gpp = None
            if gpp is not None:
                GP_PATCHES_ALL.append(gpp)
            dm = bnp_deepmerge(d)
            if dm:
                print(f'look {name}: {len(dm)} parameter patch(es) from the package\'s logs/deepmerge.aamp')
            LOOK_PROFILES.append({'k': k, 'name': name, 'dir': d, 'skip': skip_top, 'look': set(found),
                                  'packs': {pk: dict(pv) for pk, pv in PACK_LOOKS.items()},
                                  'models': dict(PACK_MODELS), 'anim': MOD_PLAYER_ANIM, 'bank': MOD_BANK,
                                  'animsets': sets, 'glider': mod_glider(d), 'gppatch': gpp,
                                  'deepmerge': dm})
            print(f'look {k}: {name}, {len(found)} model folders from {d}'
                  f'{", its own paraglider" if LOOK_PROFILES[-1]["glider"] else ""}')
        if LOOK_PROFILES:
            set_look_globals(LOOK_PROFILES[0])
            union = set()
            for p in LOOK_PROFILES:
                union |= p['look']
            LOOK.update(union)
            # (idlehair) the player AS files some look changes: every figure gets its own copy of those
            game_as = {f.name: bytes(f.data) for f in game_player_pack().get_files() if f.name.startswith('Actor/AS/')}
            for p in LOOK_PROFILES:
                if p.get('animsets'):
                    for f in p['animsets']['gp_sarc'].get_files():
                        if f.name in game_as and bytes(f.data) != game_as[f.name]:
                            AS_LOOK_DIFF.add(f.name[len('Actor/AS/'):-len('.bas')])
            if AS_LOOK_DIFF:
                print(f'look AS files: {len(AS_LOOK_DIFF)} changed by a look ({", ".join(sorted(AS_LOOK_DIFF))}): '
                      f'{"one copy per figure look" if LOOK_AS_FILES else "shared (SAVAGEWIND_COOP_LOOKASFILES=0)"}')
    elif MOD_LAYERS:
        LOOK.update(mod_looks(MOD_LAYERS))
    progress(8, 'finding the player looks')
    global ELINK_WEAPONS
    ELINK_WEAPONS = not args.no_weapon_elink
    AVATAR_PHYSICS = avatar_physics()
    HORSE_BODY_PHYSICS = horse_body_physics()
    vanilla_title = oead.Sarc(open(os.path.join(GAME, 'Pack', 'TitleBG.pack'), 'rb').read())
    vanilla_player = oead.Sarc(oead.yaz0.decompress(bytes(vanilla_title.get_file('Actor/Pack/GameROMPlayer.sbactorpack').data)))
    mod_player = vanilla_player
    if MOD_LAYERS:
        loose_gp = game_file('Actor', 'Pack', 'GameROMPlayer.sbactorpack')
        if os.path.isfile(loose_gp) and os.path.normcase(loose_gp) != os.path.normcase(os.path.join(GAME, 'Actor', 'Pack', 'GameROMPlayer.sbactorpack')):
            mod_player = oead.Sarc(oead.yaz0.decompress(open(loose_gp, 'rb').read()))
        else:
            mod_tb = game_file('Pack', 'TitleBG.pack')
            if os.path.normcase(mod_tb) != os.path.normcase(os.path.join(GAME, 'Pack', 'TitleBG.pack')):
                mf = oead.Sarc(open(mod_tb, 'rb').read()).get_file('Actor/Pack/GameROMPlayer.sbactorpack')
                if mf is not None:
                    mod_player = oead.Sarc(oead.yaz0.decompress(bytes(mf.data)))
    stole = oead.Sarc(oead.yaz0.decompress(open(game_file('Actor', 'Pack', 'Dm_PlayerStole2.sbactorpack'), 'rb').read()))
    # (name, model list: False | (folder, unit) | 'player', player AS in the pack, ActorInfo entry: 'stole' | 'model' |
    # 'player'); 'model' sets the entry's bfres/mainModel to the model list's folder/unit (Link for 'player')
    link = ('Link', 'Link')
    # The avatar's clothes: the Hylian set (Armor_001) as extra ModelData on the body model. runtime/coop.c hides the
    # body parts each piece covers with the material-group function, using the model slots at +0x30/+0x40/+0x50.
    outfit = [link, ('Armor_001', 'Armor_001_Head'), ('Armor_001', 'Armor_001_Upper'), ('Armor_001', 'Armor_001_Lower')]
    variants = [('Dm_CoopTestA', False, False, 'stole'), ('Dm_CoopTestB1', 'player', False, 'model'),
                ('Dm_CoopTestB2', False, False, 'player'), ('Dm_CoopTestB3', link, False, 'model'),
                ('Dm_CoopTestB4', link, False, 'stole'), ('Dm_CoopTestB5', ('Enemy_Bokoblin', 'Bokoblin_Red'), False, 'model'),
                ('Dm_CoopTestB6', ('Armor_001', 'Armor_001_Upper'), False, 'model'),
                ('Dm_CoopTestB7', outfit, False, 'model'),
                ('Dm_CoopLinkC', link, True, 'model'),
                ('Dm_CoopLinkD', link, True, 'model', 'PlayerItem'), ('Dm_CoopLinkE', link, True, 'model', 'NPC'),
                (AVATAR_FX_ACTOR, link, True, 'model', 'NPC'),
                (AVATAR_SND_ACTOR, link, True, 'model', 'NPC'),
                ('Dm_CoopLink', 'player', True, 'player'),
                # The sword in the avatar's hand while it swings (runtime/coop.c moves it to the avatar's Weapon_R bone)
                ('Dm_CoopSword', ('Weapon_Sword_001', 'Weapon_Sword_001'), False, 'model', 'NPC', 'CoopSword')]
    # One puppet per melee weapon (Dm_CoopW_<Sword_044>...): runtime/coop.c shows the one the other player holds while
    # swinging (Dm_CoopSword when it has none for that weapon). Model folder/unit from each weapon's own model list.
    # (protocol 14: shields and bows too, shown in the hand or on the back; the paraglider while gliding)
    variants.append(('Dm_CoopGlider', False, False, 'stole', 'NPC'))
    variants.append((BODY_ACTOR, False, False, 'stole', 'NPC'))
    variants.append((HORSE_BODY_ACTOR, False, False, 'stole', 'NPC'))
    variants.append((GLIDEFX_ACTOR, False, False, 'stole', 'NPC'))
    variants.append((BOLTFX_ACTOR, False, False, 'stole', 'NPC'))
    variants.append((STEP_ACTOR, False, False, 'stole', 'NPC'))
    for helper in SOUND_HELPERS:  # (2026-12-13, PARTNERSND3)
        variants.append((helper, False, False, 'stole', 'NPC'))
    powers = []
    bow_animations = {}
    chem_puppets = []  # (2026-12-08) elemental weapon puppets (coop_chem_anim)
    for f in pack_names():
        m = re.match(r'^Weapon_((?:Sword|Lsword|Spear|Shield|Bow)_\d+)\.sbactorpack$', f)
        if not m:
            continue
        wp = oead.Sarc(oead.yaz0.decompress(open(game_file('Actor', 'Pack', f), 'rb').read()))
        # Friendly damage (runtime/coop/pvp.inc): each melee weapon's attack power, read by the runtime from
        # coop_weapon_power.txt in the overlay folder (from the player's own files, like the rest of the overlay).
        gp = [x for x in wp.get_files() if x.name.startswith('Actor/GeneralParamList/')]
        # (protocol 35: bows too - an arrow hitting the other player does the bow's power, runtime/coop/arrows.inc)
        if gp and re.match(r'^(Sword|Lsword|Spear|Bow)_', m.group(1)):
            try:
                pw = int(oead.aamp.ParameterIO.from_binary(bytes(gp[0].data)).objects['Attack'].params['Power'].v)
                powers.append(f'Weapon_{m.group(1)} {pw}')
            except (KeyError, ValueError, TypeError):
                pass
        ml = [x for x in wp.get_files() if x.name.startswith('Actor/ModelList/')]
        if not ml:
            continue
        try:
            md = oead.aamp.ParameterIO.from_binary(bytes(ml[0].data)).lists['ModelData'].lists['ModelData_0']
            folder = str(md.objects['Base'].params['Folder'].v)
            unit = str(md.lists['Unit'].objects['Unit_0'].params['UnitName'].v)
        except KeyError:
            continue  # (a few weapons have no plain model list: they get the Traveler's Sword)
        if not folder or not unit:
            continue
        puppet = f'Dm_CoopW_{m.group(1)}'
        variants.append((puppet, (folder, unit), False, 'model', 'NPC', f'CoopW_{m.group(1)}'))
        al = [x for x in wp.get_files() if x.name.startswith('Actor/ActorLink/')]
        try:  # (2026-11-14) its sound set, for the swing sounds (runtime/coop/avatarsnd.inc)
            target = oead.aamp.ParameterIO.from_binary(bytes(al[0].data)).objects['LinkTarget'].params
            su = str(target['SlinkUser'].v)
            if su and su != 'Dummy':
                PUPPET_SLINK[puppet] = su
            eu = str(target['ElinkUser'].v)
            if eu and eu != 'Dummy' and re.match(r'^(Sword|Lsword|Spear)_', m.group(1)) and ELINK_WEAPONS:
                PUPPET_ELINK[puppet] = eu
            # (2026-12-08, GitHub #92: no fire / ice / thunder on the partner's elemental blade) An elemental weapon
            # (AI program ChemicalWeapon: Flameblade, Frostblade, Thunderblade...) shows its element through its own AS
            # list (SmallSword_Fire: ChemCharge / ChemFull) that its effect set reacts to: the puppet gets that list
            # too, like a bow, and runtime/coop/avatar.inc plays ChemFull on it (coop_chem_anim gate below).
            chem = wp.get_file('Actor/AIProgram/ChemicalWeapon.baiprog') is not None
            if m.group(1).startswith('Bow_') or chem:
                source = str(target['ASUser'].v)
                if wp.get_file(f'Actor/ASList/{source}.baslist') is not None:
                    bow_animations[puppet] = (wp, source)
                    if chem:
                        chem_puppets.append(puppet)
        except (KeyError, IndexError):
            pass
    os.makedirs(OUT, exist_ok=True)
    with open(os.path.join(OUT, 'coop_weapon_power.txt'), 'w') as f:
        f.write('\n'.join(powers) + '\n')
    # (2026-11-15) Each enemy's own Attack Power (its unarmed blows hitting the other player: runtime/coop/pvp.inc
    # foe_unarmed reads coop_enemy_power.txt). Bokoblin_Junior 4, Chuchu_Junior 2.
    epowers = []
    for f in pack_names():
        if not (f.startswith('Enemy_') and f.endswith('.sbactorpack')):
            continue
        try:
            ep = oead.Sarc(oead.yaz0.decompress(open(game_file('Actor', 'Pack', f), 'rb').read()))
            gp = [x for x in ep.get_files() if x.name.startswith('Actor/GeneralParamList/')]
            if gp:
                pio = oead.aamp.ParameterIO.from_binary(bytes(gp[0].data))
                pw = int(pio.objects['Attack'].params['Power'].v)
                # (2026-12-02, DORMANT kill) third column: the enemy's full life (General.Life), so a game that has not
                # set the enemy up yet (life 1) knows when the other players' damage killed it
                try:
                    lf = int(pio.objects['General'].params['Life'].v)
                except (KeyError, ValueError, TypeError):
                    lf = 0
                epowers.append(f'{f[:-len(".sbactorpack")]} {pw} {lf}' if lf > 0 else f'{f[:-len(".sbactorpack")]} {pw}')
        except (KeyError, ValueError, TypeError, RuntimeError):
            pass
    with open(os.path.join(OUT, 'coop_enemy_power.txt'), 'w') as f:
        f.write('\n'.join(epowers) + '\n')
    # (2026-12-02) Teleport to partner, far: the game's own travel (warp event) only goes to named start positions.
    # The overworld's shrine exits and towers (not goddess statues: arriving there starts the statue's talk) (Map/MainField/Static.smubin StartPos) as
    # "<section> <PosName> x y z" for runtime/coop/tpbuddy.inc (TPWARP).
    warp_pts = []
    try:
        boot = oead.Sarc(open(game_file('Pack', 'Bootup.pack'), 'rb').read())
        st = oead.byml.from_binary(oead.yaz0.decompress(bytes(boot.get_file('Map/MainField/Static.smubin').data)))
        okname = re.compile(r'^(StartPos_CDungeon\d{3}|StartPos_Tower\d\d)$')
        for e in st.get('StartPos', []):
            if 'PosName' not in e or 'Map' not in e or 'Translate' not in e:
                continue
            pn, sec, t = str(e['PosName']), str(e['Map']), e['Translate']
            if okname.match(pn) and re.match(r'^[A-J]-[1-8]$', sec):
                warp_pts.append(f'{sec} {pn} {float(t["X"]):.1f} {float(t["Y"]):.1f} {float(t["Z"]):.1f}')
    except (KeyError, ValueError, TypeError, RuntimeError, OSError, AttributeError) as ex:
        print(f'warp points: not read ({ex})')
    with open(os.path.join(OUT, 'coop_warp_points.txt'), 'w') as f:
        f.write('\n'.join(warp_pts) + '\n')
    print(f'warp points: {len(warp_pts)}')
    # Carried props (protocol 21: remote bombs, barrels, pots, rocks carried overhead)
    carried_props = [
        ('Dm_CoopW_RemoteBomb', ('Item_RemoteBomb', 'Item_RemoteBomb')),
        ('Dm_CoopW_RemoteBombCube', ('Item_RemoteBombCube', 'Item_RemoteBombCube')),
        ('Dm_CoopW_RemoteBomb2', ('Item_RemoteBomb', 'Item_RemoteBomb')),
        ('Dm_CoopW_RemoteBombCube2', ('Item_RemoteBombCube', 'Item_RemoteBombCube')),
        ('Dm_CoopW_Barrel', ('Obj_Barrel_A', 'Obj_Barrel_A')),
        ('Dm_CoopW_BarrelBomb', ('Obj_BarrelBomb_A', 'Obj_BarrelBomb_A_01')),
        ('Dm_CoopW_Pot', ('Obj_Pot_A', 'Obj_Pot_A_01')),
        ('Dm_CoopW_KorokStone', ('FldObj_KorokStone_A', 'FldObj_KorokStone_A_03')),
        ('Dm_CoopW_FldObj_KorokStoneLift_A_01', ('FldObj_KorokStone_A', 'FldObj_KorokStone_A_03')),
        # (2026-11-14: the arrow did not show) the arrow on the string while the partner aims
        ('Dm_CoopW_NormalArrow', ('Weapon_Arrow_001', 'Weapon_Arrow_001')),
        ('Dm_CoopW_BombArrow_A', ('Weapon_Arrow_002', 'Weapon_Arrow_002')),
        ('Dm_CoopW_ElectricArrow', ('Weapon_Arrow_004', 'Weapon_Arrow_004')),
        ('Dm_CoopW_FireArrow', ('Weapon_Arrow_005', 'Weapon_Arrow_005')),
        ('Dm_CoopW_IceArrow', ('Weapon_Arrow_006', 'Weapon_Arrow_006')),
        ('Dm_CoopW_AncientArrow', ('Weapon_Arrow_007', 'Weapon_Arrow_007')),
        # (2026-11-15, protocol 52) enemy shots flying in the other game (shots.inc shots_view)
        ('Dm_CoopW_OctRock', ('Enemy_Octarock', 'Octarock_Rock')),
        ('Dm_CoopW_OctRockSnow', ('Enemy_Octarock', 'Octarock_RockSnow')),
        ('Dm_CoopW_RockWeapon', ('Obj_Rock_Weapon', 'Rock_Weapon')),
        ('Dm_CoopW_GiantRock', ('Enemy_Giant', 'Enemy_Giant_Stone')),
    ]
    for p_name, p_model in carried_props:
        variants.append((p_name, p_model, False, 'model', 'NPC', p_name.replace('Dm_', '')))
    info = oead.byml.from_binary(oead.yaz0.decompress(open(game_file('Actor', 'ActorInfo.product.sbyml'), 'rb').read()))
    rows = [(int(h), a) for h, a in zip(info['Hashes'], info['Actors'])]
    byname = {a['name']: a for _, a in rows}
    # (protocol 49, 2026-11-15) the Sheikah Slate (actor Item_Conductor: hip / hand while a rune is used), and a model of
    # every item that can be held in the hands from the inventory (apples, materials, insects, fish...): runtime/coop/
    # avatar.inc shows the partner's held items on the avatar (Dm_CoopW_<actor name>).
    variants.append(('Dm_CoopW_Slate', ('Item_Conductor', 'Item_Conductor'), False, 'model', 'NPC', 'CoopW_Slate'))
    # (QUIVER, 2026-12-09, GitHub #105: the partner's quiver was never shown) the quiver the game puts on Link's back
    # with any bow (actor Weapon_Quiver_001): runtime/coop/avatar.inc shows it on the avatar while the partner has a bow.
    qa = byname.get('Weapon_Quiver_001')
    if qa is not None and str(qa.get('bfres', '')) and str(qa.get('mainModel', '')):
        variants.append(('Dm_CoopW_Quiver_001', (str(qa['bfres']), str(qa['mainModel'])), False, 'model', 'NPC',
                         'CoopW_Quiver_001'))
    # (NOCK, 2026-12-09, GitHub #105 "the arrow is not visible in the hand of the player holding a bow") the nocked
    # arrow: avatar.inc shows it in the avatar's right hand while the partner's bow is drawn (BowReload / BowCharge).
    na = byname.get('NormalArrow')
    if na is not None and str(na.get('bfres', '')) and str(na.get('mainModel', '')):
        variants.append(('Dm_CoopW_NormalArrow', (str(na['bfres']), str(na['mainModel'])), False, 'model', 'NPC',
                         'CoopW_NormalArrow'))
    else:
        print('arrow: no NormalArrow model in ActorInfo (NOCK puppet left out)')
    held_n = 0
    for an in sorted(byname):
        a = byname[an]
        if (str(a.get('profile', '')) not in ('Item', 'CapturedActor') or an == 'Item_Conductor' or
                not re.match(r'^(Item_|Animal_|BeeHome|Obj_)\w+$', an) or len(an) > 31):
            continue
        folder, unit = str(a.get('bfres', '')), str(a.get('mainModel', ''))
        if folder and unit and not any(v[0] == f'Dm_CoopW_{an}' for v in variants):
            variants.append((f'Dm_CoopW_{an}', (folder, unit), False, 'model', 'NPC', f'CoopW_{an}'))
            held_n += 1
    print(f'held item puppets: {held_n}')
    # (2026-11-19, play report: "picking up a half-broken barrel, the partner sees the avatar carrying a whole barrel")
    # The carried prop was chosen by name family (any *Barrel* -> Dm_CoopW_Barrel, the whole wooden barrel), so the
    # old rotten barrel Obj_BarrelOld_A_01 (its own, broken-looking model), stone barrels, hidden barrels, Korok pots and
    # crates showed the wrong model. Now each carriable map object gets a prop with its own model
    # (Dm_CoopW_<actor name>); runtime/coop/avatar.inc gear_puppet tries that exact name first (SAVAGEWIND_COOP_HELDSTATE).
    # (2026-11-20, seen in a test: a lifted rock - Obj_LiftRock*, e.g. a Korok's rock - had no prop at all: the avatar
    # held up empty hands) Lift rocks get their own prop too.
    # (2026-11-21, 11-20 evening play: a cucco lifted by the partner was invisible in their hands - Kakariko quest)
    # Cuccos (Animal_Kokko*) get one too.
    lift_n = 0
    for an in sorted(byname):
        a = byname[an]
        if (not re.match(r'^(Barrel\w*|Obj_BarrelOld\w*|Obj_HideBarrel|DgnObj_StoneBarrel\w*|Kibako\w*|'
                         r'DgnObj_KibakoDungeon\w*|Obj_KorokPot\w*|Pot|Obj_LiftRock\w*|Animal_Kokko\w*|'
                         r'AncientBall|AncientBall_Kakariko|DgnObj_(?:DLC_)?AncientBall_\w+|'
                         r'DgnObj_RemainsLithograghBall|ElectricBallGenerator|'
                         r'FldObj_(?:Championship|DarkWoods|FourJewel|GiantBrother|MacuseIseki|NakedIsland|RemainsFancier)Ball\w*|'
                         r'(?:DgnObj_(?:DLC_)?)?IceBlock\w*|SnowBowl|BrokenSnowBall|(?:DLC_)?RockBall|'
                         r'Enemy_(?:Bokoblin|Lizalfos|Moriblin)_Bone_Junior_Head)$', an) or len(an) > 31 or 'Balloon' in an or 'Switch' in an):
            continue
        folder, unit = str(a.get('bfres', '')), str(a.get('mainModel', ''))
        if folder and unit and not any(v[0] == f'Dm_CoopW_{an}' for v in variants):
            variants.append((f'Dm_CoopW_{an}', (folder, unit), False, 'model', 'NPC', f'CoopW_{an}'))
            lift_n += 1
    print(f'carried object props: {lift_n}')
    # One puppet per armor (Dm_CoopA_<Armor_001_Upper>): the armor's model (ActorInfo bfres/mainModel) with the Coop*
    # AS only; runtime/coop.c puts it on the avatar and plays the avatar's AS on it in the same frame.
    for an in sorted(byname):
        a = byname[an]
        if (not re.match(r'^Armor_\w+$', an) or an.startswith('Armor_Default') or  # (Default = no armor: bare Link)
                str(a.get('profile', '')) not in ('ArmorHead', 'ArmorUpper', 'ArmorLower')):
            continue
        folder, unit = str(a.get('bfres', '')), str(a.get('mainModel', ''))
        if folder and unit:
            variants.append((f'Dm_CoopA_{an}', (folder, unit), 'coop', 'model', 'NPC', f'CoopA_{an}'))
    # (2026-11-18: the other Links were always bald) Link's hair is the "no head armor" actor
    # Armor_Default_Head (model Armor_Default/Armor_Default_Head, in TitleBG.pack): runtime/coop/avatar.inc puts this
    # puppet on the avatar when the partner wears no head armor (SAVAGEWIND_COOP_HAIR=0 off).
    variants.append((HAIR_ACTOR, ('Armor_Default', 'Armor_Default_Head'), 'coop', 'model', 'NPC',
                     'CoopA_Armor_Default_Head'))
    # (2026-11-28: Linkle without trousers had no legs on the partner's figure; Linkle zeroes the lower body in
    # Link.sbfres and draws shorts + bare legs in Armor_Default_Lower). runtime/coop/avatar.inc puts this puppet on
    # slot 2 when the partner wears no trousers (SAVAGEWIND_COOP_DEFAULT_LOWER=0 off).
    variants.append((LOWER_DEFAULT_ACTOR, ('Armor_Default', 'Armor_Default_Lower'), 'coop', 'model', 'NPC',
                     'CoopA_Armor_Default_Lower'))
    # (2026-12-15, play test: the bow strap doesn't appear on the partner's body) Bare Link wears the 'no shirt' armor
    # Armor_Default_Upper: the chest strap that holds the back weapons (shape Belt_B on Spine_2 / Clavicle_R). The
    # sender sends "" for no upper armor, so the partner had none. runtime/coop/avatar.inc puts this puppet on slot 1
    # when the partner wears no upper armor (SAVAGEWIND_COOP_DEFAULT_UPPER=0 off).
    variants.append((UPPER_DEFAULT_ACTOR, ('Armor_Default', 'Armor_Default_Upper'), 'coop', 'model', 'NPC',
                     'CoopA_Armor_Default_Upper'))
    # (2026-12-15, POUCH) Link's two belt pouches are the armor pieces Armor_Default_Extra_00 / _01, always worn once
    # the Sheikah Slate is had (game: IsGet_PortableUnit), with any outfit. Their skeleton is only Skl_Root / Waist
    # (+ the pouch bone): runtime/coop/avatar.inc pouch_frame places them on the partner's Waist each frame, so they
    # get no AS list (an animation would move those bones). SAVAGEWIND_COOP_POUCH=0 off.
    for k in ('00', '01'):
        variants.append((f'Dm_CoopPouch_{k}', ('Armor_Default', f'Armor_Default_Extra_{k}'), False, 'model', 'NPC',
                         f'CoopPouch_{k}'))
    # (2026-11-11: the avatar's ears went through the Hylian hood) A head armor folds Link's ears by
    # ArmorHead.EarRotate (degrees x y z; Armor_001_Head: 0 50 0) of its GeneralParamList: runtime/coop/avatar.inc
    # ears_frame turns the avatar's Ear_L / Ear_R bones by it, read from coop_ear_rotate.txt (from the player's files).
    ears = []
    for an in sorted(byname):
        if not re.match(r'^Armor_\w+$', an) or str(byname[an].get('profile', '')) != 'ArmorHead':
            continue
        p = game_file('Actor', 'Pack', f'{an}.sbactorpack')
        if not os.path.exists(p):
            continue
        try:
            ap = oead.Sarc(oead.yaz0.decompress(open(p, 'rb').read()))
            gp = [x for x in ap.get_files() if x.name.startswith('Actor/GeneralParamList/')]
            r = oead.aamp.ParameterIO.from_binary(bytes(gp[0].data)).objects['ArmorHead'].params['EarRotate'].v
            if abs(r.x) + abs(r.y) + abs(r.z) > 0.01:
                ears.append(f'{an} {r.x:g} {r.y:g} {r.z:g}')
        except (KeyError, IndexError, RuntimeError, ValueError):
            continue
    with open(os.path.join(OUT, 'coop_ear_rotate.txt'), 'w') as f:
        f.write('\n'.join(ears) + '\n')
    armor_dye_files(args)
    # (2026-11-20) play_coop.ps1 reruns setup when this stamp differs from its own (bump both together)
    with open(os.path.join(OUT, 'coop_overlay_version.txt'), 'w') as f:
        f.write(OVERLAY_VERSION + '\n')
    if args.play:
        variants = [v for v in variants if v[0] in ('Dm_CoopLinkE', AVATAR_FX_ACTOR, AVATAR_SND_ACTOR, STEP_ACTOR, 'Dm_CoopSword',
                                                    'Dm_CoopGlider', BODY_ACTOR, HORSE_BODY_ACTOR, GLIDEFX_ACTOR, BOLTFX_ACTOR) or
                    v[0] in SOUND_HELPERS or v[0].startswith(('Dm_CoopW_', 'Dm_CoopA_', 'Dm_CoopPouch_'))]
    profiles = LOOK_PROFILES or ([{'k': 1, 'name': 'Mod look', 'dirs': [d for d, _, _ in MOD_LAYERS],
                                    'look': set(LOOK), 'packs': PACK_LOOKS,
                                    'models': PACK_MODELS, 'anim': MOD_PLAYER_ANIM, 'bank': MOD_BANK}] if LOOK else [])
    if profiles:  # (mod looks, see LOOK; 2026-12-01 multi-look: one set of figures per look)
        union_look = set()
        for p in profiles:
            union_look |= p['look']
        any_anim = any(p['anim'] is not None for p in profiles)
        out = []
        for v in variants:
            if not v[0].startswith(('Dm_CoopLink', 'Dm_CoopA_')):
                out.append(v)
                continue
            # the plain copies (CoopV_): the game's models for every folder any look changes, once
            LOOK, PACK_LOOKS, PACK_MODELS, MOD_PLAYER_ANIM = union_look, {}, {}, None
            if uses_look(v[1]) or any_anim:
                pv = list(v)
                pv[1] = look_model(v[1], 'CoopV_')
                out.append(tuple(pv))
            else:
                out.append(v)
            if len(v) < 5:  # (no profile: not a figure actor)
                continue
            for p in profiles:
                set_look_globals(p)
                if not (uses_look(v[1]) or p['anim'] is not None):
                    continue
                m = list(v)
                m[1] = look_model(v[1], look_m_prefix(p['k']))
                if v[0].startswith('Dm_CoopA_'):
                    m[0] = ('Dm_CoopM_' if p['k'] <= 1 else f'Dm_CoopM{look_tag(p["k"])}_') + v[0][9:]
                else:
                    if p['k'] <= 1:
                        m[0] = v[0] + '_M'
                    else:  # (2026-12-01) a short letter name: Dm_CoopLnkSA (13; the 15/16-byte names failed)
                        m[0] = 'Dm_CoopLnk' + v[0][11:] + look_tag(p['k'])
                if len(m) == 5:
                    m.append('CoopLink')
                if m[5].startswith('CoopA_'):
                    # (2026-12-01 hairfix) the model list name of a look's armor / hair puppet. Look 2's model folder
                    # prefix is CoopA_, the same as the vanilla puppets' list names (CoopA_Armor_Default_Head), so
                    # Dm_CoopMA_* and Dm_CoopA_* shared one cached list: whichever figure spawned first on a PC gave
                    # the other its hair / shorts / armor (Link drawn with Zelda's hair). Look 2+: CoopM<tag>_.
                    # (SAVAGEWIND_COOP_LOOKLISTFIX=0: the old shared names)
                    old = os.environ.get('SAVAGEWIND_COOP_LOOKLISTFIX') == '0'
                    m[5] = (look_m_prefix(p['k']) if p['k'] <= 1 or old
                            else f'CoopM{look_tag(p["k"])}_') + m[5][6:]
                else:
                    m[5] = look_list_name(m[5], p['k'])  # (own model list name: CoopLinkM, CoopLink2)
                out.append(tuple(m + [p['k']]))
        variants = out
        # (hairglider) each look with its own paraglider: Dm_CoopGlider<tag>; the vanilla one then uses the game's copy
        GLIDER_VARIANTS.clear()
        for p in profiles:
            if p.get('glider') and any(v[0] == 'Dm_CoopGlider' for v in variants):
                tag = look_tag(p['k'])
                GLIDER_VARIANTS[f'Dm_CoopGlider{tag}'] = (glider_folder(p['k']), f'CoopGlider{tag}')
                variants.append((f'Dm_CoopGlider{tag}', False, False, 'stole', 'NPC'))
        if GLIDER_VARIANTS:
            GLIDER_VARIANTS['Dm_CoopGlider'] = (glider_folder(0), 'CoopGliderV')
            print(f'look gliders: {", ".join(sorted(GLIDER_VARIANTS))}')
        n_look = sum(look_of_actor(v[0]) > 0 for v in variants)
        print(f'mod look{"s" if len(profiles) > 1 else ""}: {len(union_look)} model folders '
              f'({", ".join(sorted(union_look)[:6])}...), {n_look} figure actors for them, '
              f'{len(profiles)} look(s): {", ".join(p["name"] for p in profiles)}')
        with open(os.path.join(OUT, 'coop_looks.txt'), 'w', encoding='utf-8') as f:
            for p in profiles:
                f.write(f'{p["k"]} {p["name"]}\n')
        with open(look_mark, 'w') as f:  # (an older build_overlay.py reads this one: look 1 is there)
            f.write(f'{len(profiles[0]["look"])} model folders\n')
    sizes = {}
    progress(10, 'building the co-op figures')
    for vi, v in enumerate(variants):
        if vi % 5 == 0:
            progress(10 + 60.0 * vi / max(1, len(variants)), f'figure {vi + 1}/{max(1, len(variants))}')
        lk = look_of_actor(v[0])
        for p in profiles:
            if p['k'] == lk:
                set_look_globals(p)
                break
        is_m = lk > 0
        sizes[v[0]] = make_pack(stole, mod_player if is_m else vanilla_player, v[0], v[1], v[2],
                                v[4] if len(v) > 4 else None, v[5] if len(v) > 5 else 'CoopLink',
                                bow_as=bow_animations.get(v[0]), is_mod_look=is_m, look=lk or 1)
    if VOICE_KEYS:  # (2026-12-01) the voice AS -> SLink key table the runtime uses for per-look voices
        with open(os.path.join(OUT, 'coop_voice_keys.txt'), 'w', encoding='utf-8') as f:
            for k, v in sorted(VOICE_KEYS.items()):
                for key in v:  # (2026-12-04) one line per key: an AS with several keys has several lines
                    f.write(f'{k} {key}\n')
        print(f'voice keys: {len(VOICE_KEYS)} voice/face AS, {sum(map(len, VOICE_KEYS.values()))} keys')

    # ActorInfo: entries copied from the puppet's (Link's model where the pack has it); sorted by crc32 of the name
    progress(70, 'writing the actor list')
    src = byname['GameROMPlayer']
    for v in variants:
        name, model, _, entry = v[:4]
        base = look_base(name)
        e = oead.byml.Hash(dict(byname['Dm_PlayerStole2']))
        e['name'] = name
        # (2026-11-11) Copied from Dm_PlayerStole2 (the paraglider), the entry named the paraglider's effect set
        # ("elink": PlayerStole2). On the avatar and the armor / gear puppets it drew thin white air-trail ribbons
        # behind a running avatar (a little puff of air). Only the paraglider puppet keeps it.
        if (entry != 'stole' or name in (BODY_ACTOR, HORSE_BODY_ACTOR)) and 'elink' in e:
            del e['elink']
        if base in (AVATAR_FX_ACTOR, AVATAR_SND_ACTOR):  # (2026-11-14) the player's effect set, and room in its heap for it
            e['elink'] = src['elink']
            if int(src['instSize']) > int(e['instSize']):
                e['instSize'] = oead.S32(int(src['instSize']))
        if base == AVATAR_SND_ACTOR:  # (2026-11-14) and its sound set
            e['slink'] = src['slink']
        if name == STEP_ACTOR:  # (2026-11-14) footstep sounds only (no paraglider effects)
            if 'elink' in e:
                del e['elink']
            e['slink'] = 'PlayerFootStep'
        if name in SOUND_HELPERS:  # (2026-12-13, PARTNERSND3) one sound set, no effects
            if 'elink' in e:
                del e['elink']
            e['slink'] = SOUND_HELPERS[name]
        if name == BOLTFX_ACTOR:  # (2026-12-08, #31-a) the element objects' effect set (the lightning warning sparks)
            e['elink'] = 'Chemical'
        if name in PUPPET_SLINK:  # (2026-11-14) the real weapon's sound set (ActorInfo slink, e.g. Weapon_Sword_Metal)
            wr = byname.get('Weapon_' + name[9:])
            if wr is not None and 'slink' in wr:
                e['slink'] = wr['slink']
        if name in PUPPET_ELINK:  # (2026-11-16) and its effect set (ActorInfo elink)
            wr = byname.get('Weapon_' + name[9:])
            if wr is not None and 'elink' in wr:
                e['elink'] = wr['elink']
        # Without a traverseDist the game deletes the avatar once it is ~60 m from the local player (seen 2026-11-07:
        # recreated every 3 s at 65 m). Enemies use 150, NPCs 200-500; 99999 is the game's own "never" value.
        e['traverseDist'] = oead.F32(99999.0)
        # (2026-11-13) The actor's own heap is instSize bytes. The paraglider's 86728 is too small for many armor /
        # weapon models (Armor_046_Head needs ~225 KB): the model setup then got a null block and the game crashed
        # (flaky: test_avatar_look, Divine Beast boss arenas). A puppet gets at least its real item's instSize.
        if base.startswith(('Dm_CoopA_', 'Dm_CoopW_')):
            base = base[9:]
            # (2026-11-14: weapon puppets are Dm_CoopW_<Sword_044>, the real actor Weapon_Sword_044; they now carry
            # a sound set too, so they need the real weapon's heap size)
            real = byname.get(base) or byname.get('Weapon_' + base) or byname.get(base.rsplit('_', 1)[0])
            if real is not None and 'instSize' in real and int(real['instSize']) > int(e['instSize']):
                e['instSize'] = oead.S32(int(real['instSize']))
        if len(v) > 4:
            e['profile'] = v[4]
        if entry in ('model', 'player'):
            folder, unit = model if isinstance(model, tuple) else model[0] if isinstance(model, list) else link
            e['bfres'] = folder
            e['mainModel'] = unit
        if name in GLIDER_VARIANTS:  # (hairglider) the renamed paraglider copy
            e['bfres'] = e['mainModel'] = GLIDER_VARIANTS[name][0]
        if entry == 'player':
            e['aabbMin'] = src['aabbMin']
            e['aabbMax'] = src['aabbMax']
            e['boundingForTraverse'] = src['boundingForTraverse']
            e['instSize'] = oead.S32(int(src['instSize']))
            if 'elink' in e:
                del e['elink']
        if HEAP_SCALE != 1.0 and 'instSize' in e:  # (see HEAP_SCALE)
            e['instSize'] = oead.S32(int(int(e['instSize']) * HEAP_SCALE))
        rows.append((zlib.crc32(name.encode()), e))
    sizes[BOOM_ACTOR] = make_boom()  # (protocol 33: the other player's bomb blast, BarrelBomb's entry renamed)
    e = oead.byml.Hash(dict(byname['BarrelBomb']))
    e['name'] = BOOM_ACTOR
    if os.environ.get('SAVAGEWIND_COOP_BOOMLOOK') != '0':  # (#3: the rune bomb's effect / sound sets, as in make_boom)
        rb = byname.get('RemoteBomb')
        for k in ('elink', 'slink'):
            if rb is not None and k in rb:
                e[k] = rb[k]
            elif k in e:
                del e[k]
    e['traverseDist'] = oead.F32(99999.0)
    rows.append((zlib.crc32(BOOM_ACTOR.encode()), e))
    # (2026-11-14) The other player's horse: body, mane, saddle and reins puppets (runtime/coop/horse.inc). Entry from
    # Dm_PlayerStole2's (DemoDummy puppet), with the real actor's model, bounds and (at least) its heap size.
    nh = 0
    progress(75, 'building the horse figures')
    for real, body in horse_variants():
        r = byname.get(real)
        if r is None or not str(r.get('bfres', '')) or not str(r.get('mainModel', '')):
            continue
        name = HORSE_PREFIX + real
        sizes[name] = make_horse_pack(stole, real, body)
        nh += 1
        e = oead.byml.Hash(dict(byname['Dm_PlayerStole2']))
        e['name'] = name
        if 'elink' in e:
            del e['elink']
        e['profile'] = 'NPC'
        e['bfres'], e['mainModel'] = r['bfres'], r['mainModel']
        for k in ('aabbMin', 'aabbMax', 'boundingForTraverse'):
            if k in r:
                e[k] = r[k]
        if 'instSize' in r and int(r['instSize']) > int(e['instSize']):
            e['instSize'] = oead.S32(int(r['instSize']))
        if HEAP_SCALE != 1.0 and 'instSize' in e:  # (2026-11-21: a tester's crash 2 was a new horse puppet's AS setup)
            e['instSize'] = oead.S32(int(int(e['instSize']) * HEAP_SCALE))
        e['traverseDist'] = oead.F32(99999.0)
        rows.append((zlib.crc32(name.encode()), e))
    rows.sort(key=lambda r: r[0])
    progress(82, 'writing the tables')
    info['Hashes'] = oead.byml.Array([oead.U32(h) if h > 0x7FFFFFFF else oead.S32(h) for h, _ in rows])
    info['Actors'] = oead.byml.Array([a for _, a in rows])
    with open_new(os.path.join(OUT, 'Actor', 'ActorInfo.product.sbyml')) as f:
        f.write(oead.yaz0.compress(oead.byml.to_binary(info, big_endian=False, version=2)))
    write_tables(vanilla_player, OUT)
    # Runtime feature gate for overlays built before bow animations were added.
    with open(os.path.join(OUT, 'coop_bow_anim'), 'w'):
        pass
    with open(os.path.join(OUT, 'coop_chem_anim'), 'w', newline='\n') as f:  # (2026-12-08: the elemental weapon puppets, one a line)
        f.write(''.join(p + '\n' for p in sorted(chem_puppets)))
    shown = {k: v for k, v in sizes.items() if not k.startswith(('Dm_CoopW_', 'Dm_CoopA_', 'Dm_CoopM_', HORSE_PREFIX))}
    nw = sum(k.startswith('Dm_CoopW_') for k in sizes)
    print(f'{OUT}: {shown} + {nw} weapon/shield/bow puppets + {len(sizes) - len(shown) - nw - nh} armor puppets + '
          f'{nh} horse puppets, ActorInfo {len(info["Actors"])} actors')
    if LOOK_PROFILES:  # (2026-12-01, multi-look) one folder per character: coop_look, coop_look2, ...
        n_pass = len(LOOK_PROFILES) + (1 if MOD_LAYERS else 0)
        for pi, p in enumerate(LOOK_PROFILES):
            _MOD_SPAN = (85 + 14.0 * pi / n_pass, 85 + 14.0 * (pi + 1) / n_pass, f'look "{p["name"]}"')
            set_look_globals(p)
            LINK_DIR = look_dir_name(p['k'])
            LINK_M_PREFIX = look_m_prefix(p['k'])
            LINK_LNK_M = 'LnkM' if p['k'] <= 1 else f'Lnk{look_tag(p["k"])}'
            LINK_K = p['k']
            LINK_LIST = MOD_LIST if p['k'] <= 1 else f'coop_mod_files{p["k"]}.txt'
            linked, copied, kept = link_mods([(p['dir'], p.get('skip', False), p['name'])], OUT)
            print(f'look {p["k"]} ({p["name"]}): {linked} files linked, {copied} copied, {kept} already built by co-op')
            align_look_skeletons(OUT, LINK_M_PREFIX, LINK_LNK_M)  # (figures2: the look's armor on its body's skeleton)
        if MOD_LAYERS:  # (per-mod looks) the world mods (no character look) apply in full, with no look state left over
            _MOD_SPAN = (85 + 14.0 * (n_pass - 1) / n_pass, 99.0, 'world mods')
            LOOKS_ONLY = False
            LOOK, PACK_LOOKS, PACK_MODELS, MOD_PLAYER_ANIM = set(), {}, {}, None
            LINK_K, LINK_LIST = 0, 'coop_mod_files_world.txt'
            linked, copied, kept = link_mods(MOD_LAYERS, OUT)
            print(f'world mods: {len(MOD_LAYERS)} layer(s) [{", ".join(l for _d, _s, l in MOD_LAYERS)}]: '
                  f'{linked} files linked, {copied} copied, {kept} already built by co-op')
            report_fallback_safe()
        world_packs(OUT)
        look_dye_models(args, OUT)
        patch_look_rstb(OUT)
    elif MOD_LAYERS:
        linked, copied, kept = link_mods(MOD_LAYERS, OUT)
        labels = ', '.join(label for _d, _s, label in MOD_LAYERS)
        print(f'mods: {len(MOD_LAYERS)} layer(s) [{labels}]: {linked} files linked, {copied} copied, {kept} already built by co-op')
        report_fallback_safe()
        if LOOK:
            align_look_skeletons(OUT, 'CoopM_', 'LnkM')  # (figures2)
            look_dye_models(args, OUT)
            patch_look_rstb(OUT)
    write_mod_quests(OUT)  # (MODQUESTS)
    # (2026-12-08, discussion 15 split-screen test) Switching SWMM profiles left the earlier looks' figure packs in the
    # overlay (151 Dm_CoopM_* armor parts Zelda's Ballad does not change, all of Dm_CoopMA_/MB_): the partner's game
    # tried Dm_CoopM_Armor_210_Lower, whose model CoopM_210 was gone, was refused 11 times, and each refusal held all
    # spawns 5-10 s, so her hair and other parts came late. Look figure packs this build did not write are removed
    # (only when it wrote figures). SAVAGEWIND_COOP_STALEFIG=0: off.
    packs_dir = os.path.join(OUT, 'Actor', 'Pack')
    if os.environ.get('SAVAGEWIND_COOP_STALEFIG') != '0' and os.path.isdir(packs_dir):
        figs = [f for f in os.listdir(packs_dir) if f.endswith('.sbactorpack')
                and re.match(r'Dm_Coop(M[A-Z]?_|Lnk[A-Z][A-Z]\.|Glider[A-Z]\.)', f)]
        fresh = [f for f in os.listdir(packs_dir) if f.startswith('Dm_Coop') and f.endswith('.sbactorpack')
                 and os.path.getmtime(os.path.join(packs_dir, f)) >= t0 - 2]
        if fresh:
            gone = 0
            for f in figs:
                fp = os.path.join(packs_dir, f)
                if os.path.getmtime(fp) < t0 - 2:
                    try:
                        os.remove(fp)
                        gone += 1
                    except OSError:
                        pass
            if gone:
                print(f'figures: {gone} pack(s) of earlier looks removed (no longer built)')
    mod_names = list(args.mod_name)
    if not mod_names:  # (no names from the launcher: the looks and the layers' labels)
        mod_names = [p['name'] for p in LOOK_PROFILES]
        for d, _s, label in MOD_LAYERS:  # (SWMM's merged overlay lists its own mods: keep its lines)
            own = os.path.join(d, MODS_MANIFEST)
            lines = []
            if os.path.isfile(own):
                with open(own, encoding='utf-8', errors='replace') as f:
                    lines = [ln.strip() for ln in f if ln.strip() and not ln.lstrip().startswith('#')]
            mod_names += lines or [label]
    write_mods_manifest(OUT, mod_names if (MOD_LAYERS or LOOK_PROFILES) else [])
    with open(os.path.join(OUT, 'coop_mods_stamp.txt'), 'w') as f:  # (launcher: rebuild when the mods change)
        f.write((args.mods_stamp if (MOD_LAYERS or LOOK_PROFILES) else 'none') + '\n')
    progress(100, 'done')


if __name__ == '__main__':
    sys.exit(main())
