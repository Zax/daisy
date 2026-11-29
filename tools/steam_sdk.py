"""steam_sdk.py <kit folder>: makes the Steam bridge's tables (w64/steam_gen.h, w64/steam_structs.h) on this Mac.

DAISY does not include Valve's files. The interface tables the bridge is generated from are part of Valve's Proton
(lsteamclient), which Valve publishes under its own Steamworks license, so they are downloaded here, from Valve's own
public repository at one fixed commit, checked against the checksums below, and turned into the bridge by
gen_steam.py on the user's Mac, the way the user gets Steam itself from Valve. This runs once; later Steam games reuse
the result. Prints OK, or FAILED: <why> (then the game is built without the bridge and Steam features do not work)."""
import hashlib, os, shutil, subprocess, sys, tempfile

COMMIT = 'e78e12322b45bb31e95420a98d41e9aa13c2c07f'   # Proton 11.0, the tables gen_steam.py was written against
URL = 'https://raw.githubusercontent.com/ValveSoftware/Proton/' + COMMIT + '/lsteamclient/'
FILES = {
    'steamclient_structs_generated.h': 'b193d004f55886175079931683c072e676245e98353ad524a3078ffb97185633',
    'unixlib_generated.cpp': '1c4b2ff9ed646c2a650bf0b828f6a602373ffeba64a6819d5334a0caa227fdaa',
    'winISteamAppList.c': '71439a04313d0b57f5b9402a925e96828450256b4cb1c1228e6991d33db6203e',
    'winISteamApps.c': '9925860d35b29cbf9010a4e092d2b0b1cca66133acfd4e561984bb91a8d71aaf',
    'winISteamAppTicket.c': 'ffbaf7835b3744cbaa28c015c22d732850371a6de29f9cb10f33421bd8b9b82d',
    'winISteamBilling.c': '6d33c189d1cf650e8d26af6f63efc1a92378b56f39511da62325329cc724ad0b',
    'winISteamClient.c': '36a267e4bb3e290eee5f29f0fbbee3cec6bb344681edcb6091a3e62be186be50',
    'winISteamController.c': '42384a259778d2c38d4856e91a2eef1676cb9fd7d960716a9b1754bdb04bb597',
    'winISteamFriends.c': '9a3bef9b8f89436ed62fc9fd8834651d7f0349d363e2908231fdda76a264d536',
    'winISteamGameCoordinator.c': '092edb6df85289874994fec46007ae62a1aa83dd89e6ddd199260199483376ed',
    'winISteamGameSearch.c': 'e88c62df57b5bd2e13a163f699dfa30d2d9b938b4fbc21eb7bc3ee8f44ed7b11',
    'winISteamGameServer.c': 'b62d7d5d937f4c4d7684397155662bdb24b17f459a12498da946fdfd6b95cdde',
    'winISteamGameServerStats.c': '5bcab6b02f8cbde4dcde0f74a09d929fc8da0c393837f4c7a4042cb2d5f522f6',
    'winISteamGameStats.c': '3576414debcdf4b945fddaa7ade9aa65bbcac9a55b1b21aa058f4e51db396ec6',
    'winISteamHTMLSurface.c': '399d3c48eba28477246e4be903feaf8a6c3db3cf64fffa706fee1cddf734f96f',
    'winISteamHTTP.c': '1366d34fede83be1b4b29e6005c93bf9f568f9f90e19d0fbb8ffeb56cb3d16f4',
    'winISteamInput.c': '64654947dc2433c66d27041a4d80fabeae1ad09abe7fd18405c560ad551953b6',
    'winISteamInventory.c': '1e14b959ff636bf4a102274a52b8f1f40dd55cb22f20faf33695a1c60b0af0a3',
    'winISteamMasterServerUpdater.c': '3cb7e10dfd5a1e11f6553aa3b5aca63040552735844ea9d67cb37ea84e5b2317',
    'winISteamMatchmaking.c': '17332ad46ec226bd204082c23b2a75e25597c5ff93e254f6c7288bfac4afe286',
    'winISteamMatchmakingServers.c': '7689de43f06b2466462ce7266c19452ed73e6e40100d24aa5dde4854d1c04d3d',
    'winISteamMusic.c': 'c4fea666e6e31706ef965ca27b1e4320e265c69bdbef8d24c7f063a28182138c',
    'winISteamMusicRemote.c': '0fd40f3ff53792f45c70cca5b3f3034c66a5cb46124f0d0413ebc16882698177',
    'winISteamNetworking.c': 'd240d9f735436772c26efe3bb94f342b4f3bd20db59fd538066b99b050e94652',
    'winISteamNetworkingFakeUDPPort.c': '757a238a0ef53edab458a52a0d4fc0bef7939ac1056dbc9a6a4d80f8c3ebecb6',
    'winISteamNetworkingMessages.c': 'ae4ebc13fba52357e073c0bed389fb64e00da905996c72519c0dde3ff4b948dd',
    'winISteamNetworkingSockets.c': '32d6fe52468acecede3f8468784021b629eb4831d952e2ac682a054f084e4595',
    'winISteamNetworkingSocketsSerialized.c': '2beabe1c297d9bcaa8e9ea4928ba2672fedce8eb67cbe947ae36205f7ff98def',
    'winISteamNetworkingUtils.c': '930bc399fad1e8a31ad26d75d1da54692740f78be7d60f80cfa576347d3a9e86',
    'winISteamParentalSettings.c': '37a41cb00e923356c90bb1655e05c5f0953f3adf64a4f30557197d9990963549',
    'winISteamParties.c': '4e35db7aa8d58ce51b1d74500da1f63427104336a0c8be5942ebf16a480c48da',
    'winISteamRemotePlay.c': '7e9b80d17bbc27cc292bc0eaf2e6ddcf8de118e92637ae29a6299c092bc5eb0f',
    'winISteamRemoteStorage.c': '42f40a1ff8f281ae9cf2d92a1e1ec14a49e4dfea86fe524af673ea099e0478f5',
    'winISteamScreenshots.c': '2752c8c7cb7f8eaec3c5214d42a379961a34b43d0a6994023b45720029ca09cc',
    'winISteamTimeline.c': 'ace2d224c19db110cce4c251f1c14817b72aa84b4ed968b591e056d8bcdbb167',
    'winISteamUGC.c': 'f128fbcaf0c52375a1236f39d38d4d0957af14908339234c26bd02c07ef637e5',
    'winISteamUnifiedMessages.c': 'eb9dc93f696ef5c03d098947ca9634763e2b1658e98e520274c1acbfe7d60d60',
    'winISteamUser.c': '726b16c9d8427dfc33b076c379ecad2862897fcb64b151760221d14ad8b630fc',
    'winISteamUserStats.c': 'deca5287eacd30ca90bd9bc3e81a1446ddc642aa369657cdbd37c9f47a6ff5c7',
    'winISteamUtils.c': '3d780dc345a9bad9ed35c535b1877a0b78d917168c745efe8f69d71c7689db87',
    'winISteamVideo.c': 'b04c7fcfdf023e02488d53ce5c9acf1c3f7ec1a913f7a6c4871be14d8ed17265',
}
OUTS = ('steam_gen.h', 'steam_structs.h')


def main():
    kit = os.path.abspath(sys.argv[1]); w64 = os.path.join(kit, 'w64'); stamp = os.path.join(w64, 'steam_tables.commit')
    # the stamp names the Proton commit and the generator itself, so a DAISY update that changes gen_steam.py remakes the tables
    gen = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'gen_steam.py')
    want = COMMIT + ' ' + hashlib.sha256(open(gen, 'rb').read()).hexdigest()[:16]
    if all(os.path.isfile(os.path.join(w64, o)) for o in OUTS) and os.path.isfile(stamp) and open(stamp).read().strip() == want:
        print('OK (already made)'); return 0
    tmp = tempfile.mkdtemp(prefix='daisy-steam.')
    try:
        src = os.path.join(tmp, 'lsteamclient'); os.makedirs(src); os.makedirs(os.path.join(tmp, 'out', 'w64'))
        cmd = ['/usr/bin/curl', '-fsSL', '--retry', '2', '--max-time', '300', '-Z']
        for f in FILES: cmd += ['-o', os.path.join(src, f), URL + f]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode:
            print('FAILED: could not download the Steam tables from Valve (' + (r.stderr.strip().splitlines() or ['no network'])[-1] + ')'); return 1
        for f, want in FILES.items():
            got = hashlib.sha256(open(os.path.join(src, f), 'rb').read()).hexdigest()
            if got != want: print(f'FAILED: {f} from Valve is not the expected file (checksum {got[:12]})'); return 1
        r = subprocess.run([sys.executable, '-I', '-B', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'gen_steam.py'), src, os.path.join(tmp, 'out')],
                           capture_output=True, text=True)
        if r.returncode: print('FAILED: making the bridge tables: ' + (r.stderr.strip().splitlines() or ['?'])[-1]); return 1
        for o in OUTS:
            shutil.copy(os.path.join(tmp, 'out', 'w64', o), os.path.join(w64, o + '.t')); os.replace(os.path.join(w64, o + '.t'), os.path.join(w64, o))
        with open(stamp + '.t', 'w') as f: f.write(want + '\n')
        os.replace(stamp + '.t', stamp)
        print('OK'); return 0
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == '__main__':
    sys.exit(main())
