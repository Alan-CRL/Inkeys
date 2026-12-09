import sys, os, subprocess
# 用法：python variant.py <name> <off1,off2,...>   可关掉的项：grow shrink landing scope carry subset skiprefill prior
name, offs = sys.argv[1], set(filter(None, sys.argv[2].split(','))) if len(sys.argv) > 2 else set()
root = 'D:/Project/Inkeys/Repo/Inkeys-draw'
s = open(root + '/Inkeys/Inkeys/CV/VisualMotionTracker.cpp', 'rb').read()
def off(key, a, b):
    global s
    if key in offs:
        assert s.count(a) == 1, (key, s.count(a))
        s = s.replace(a, b)
off('grow', b'if (!economy.skipRefill)\r\n\t\t\t{\r\n\t\t\t\tconst auto grown', b'if (false)\r\n\t\t\t{\r\n\t\t\t\tconst auto grown')
off('shrink', b'if (patches.size() < 3 && shrink < 2 &&', b'if (patches.size() < 3 && shrink < 0 &&')
off('landing', b'if (IdentityMember(membership, reference, tile)) return true;', b'return IdentityMember(membership, reference, tile);')
off('scope', b'return locked ? (sourceSupport | motion.currentBounds) & imageBounds : cv::Rect{}; };', b'return locked ? sourceSupport : cv::Rect{}; };')
if 'scope' in offs:
    a = b'locked ? (sourceSupport | support | motion.currentBounds) & imageBounds : cv::Rect{}'
    assert s.count(a) == 1; s = s.replace(a, b'locked ? sourceSupport | support : cv::Rect{}')
off('carry', b'economy.carryIdentity = identityCarries < IdentityCarryLimit', b'economy.carryIdentity = false && identityCarries < IdentityCarryLimit')
off('subset', b'economy.subsetFlow = true;', b'economy.subsetFlow = false;')
off('skiprefill', b'economy.skipRefill = refillSkips < RefillSkipLimit', b'economy.skipRefill = false && refillSkips < RefillSkipLimit')
off('prior', b'const bool usePrior = targetId && lastInterval > 0', b'const bool usePrior = false && targetId && lastInterval > 0')
d = root + '/Build/ScrollFollow/var_' + name
os.makedirs(d + '/Inkeys/Inkeys/CV', exist_ok=True); os.makedirs(d + '/InkeysHeadlessTests', exist_ok=True)
open(d + '/Inkeys/Inkeys/CV/VisualMotionTracker.cpp', 'wb').write(s)
import shutil
shutil.copy(root + '/Inkeys/Inkeys/CV/VisualMotionTracker.h', d + '/Inkeys/Inkeys/CV/')
shutil.copy(root + '/InkeysHeadlessTests/visual_target_tests.cpp', d + '/InkeysHeadlessTests/')
cmd = open(root + '/Build/ScrollFollow/build_target_prof.cmd').read().replace('prof', 'var_' + name)
open(root + '/Build/ScrollFollow/build_var_' + name + '.cmd', 'w', newline='\r\n').write(cmd)
print('variant', name, 'off:', sorted(offs))
