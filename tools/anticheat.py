"""Anti-cheat names, one list for the whole tool: never loaded, faked or bypassed; the app is built for single player with no network."""
import os, re
AC = re.compile(r'easyanticheat|easy-anti-cheat|battleye|beclient|beservice|start_protected_game|equ8|xigncode|x3\.xem|nprotect|gameguard|vanguard|vgk\.|faceit|mhyprot|punkbuster|ricochet\w*\.(?:dll|sys)|anticheatexpert|\bace-|tersafe|hackshield', re.I)
def found(top): return sorted({n for q, ds, fs in os.walk(top) for n in ds + fs if AC.search(n)})
