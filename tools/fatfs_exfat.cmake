# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
#
# The card in a T-Deck or a T-Display P4 may be an SDXC one, 64 GB and up, and those are sold formatted exFAT. ESP-IDF's FAT component
# (ChaN's FatFs) reads exFAT, and leaves it switched off in a header of its own with no setting for it ("Optional exFAT
# Support" in ESP-IDF's documentation, which also says to look at exFAT's licensing before selling anything with it
# in). So their builds use a copy of that component, made here from the ESP-IDF it is built with, with three things
# changed. Each is looked for exactly as ESP-IDF v5.5.7 has it, and the build stops if it isn't found once and only
# once: with another ESP-IDF, see what it has there and change this file to suit.
#
#   1. exFAT is on (ffconf.h).
#   2. A broken entry in an exFAT folder is stepped over (ff.c, dir_read). A file's entry there is a block of three or
#      more 32-byte entries with a sum over all of them, and a block can lie across two sectors, which are written one
#      after the other. A card pulled out, or the battery gone, between the two leaves half a block. FatFs as it comes
#      answers that with an internal error for whatever is looked for past it: every file after it in the folder is out
#      of reach, and nothing new can be made there, until a computer has repaired the card. With this, the broken block
#      is not a file and the rest of the folder is as it was.
#   3. A block whose sum is wrong and which is otherwise whole is taken as it is (ff.c, load_xdir). That is what the cut
#      leaves when a file that was already there is closed: its first entry, the one with the sum and the times, is
#      alone at the end of a sector and is the new one; the entries after it are the old ones, and say truly what the
#      file was before. So the file is there as it last was (a log keeps all but its last line) and is made right the
#      next time it is written. Told from rubbish by the name's own sum, which is in the block, and its sizes.
# FAT32 needs none of it: there a file is one entry in one sector, and FatFs passes over the leftovers of a long name.
#
# It is tested on a computer against cards cut at every stage of a write (host/test_card.c, which builds the same copy).
#
# In the firmware's build:   include(tools/fatfs_exfat.cmake), then tropo_fatfs(<ESP-IDF>/components/fatfs <to>)
# By itself:                 cmake -DFROM=<ESP-IDF>/components/fatfs -DTO=<to> -P tools/fatfs_exfat.cmake
# Either way <to>/fatfs is the copy; a file in it is written only when it would change.

# One piece of a file's text for another, where it is found once and only once
function(tropo_swap text_var name was now)
    set(text "${${text_var}}")
    string(LENGTH "${text}" all)
    string(LENGTH "${was}" piece)
    string(REPLACE "${was}" "" without "${text}")
    string(LENGTH "${without}" rest)
    math(EXPR times "(${all} - ${rest}) / ${piece}")
    if(NOT times EQUAL 1)
        message(FATAL_ERROR "tools/fatfs_exfat.cmake: ESP-IDF's FatFs isn't as it was in v5.5.7 (${name}: found "
                            "${times} times, not once). See what this ESP-IDF has there, and change that file to suit")
    endif()
    string(REPLACE "${was}" "${now}" text "${text}")
    set(${text_var} "${text}" PARENT_SCOPE)
endfunction()

function(tropo_write path text)
    set(had "")
    if(EXISTS ${path})
        file(READ ${path} had)
    endif()
    if(NOT had STREQUAL text)		# (so that nothing is built again for nothing)
        file(WRITE ${path} "${text}")
    endif()
endfunction()

function(tropo_fatfs from to)
    if(NOT EXISTS ${from}/src/ff.c)
        message(FATAL_ERROR "tools/fatfs_exfat.cmake: no FatFs in ${from}")
    endif()
    file(COPY ${from} DESTINATION ${to}
         PATTERN test_apps EXCLUDE PATTERN host_test EXCLUDE PATTERN ffconf.h EXCLUDE PATTERN ff.c EXCLUDE)

    # 1
    file(READ ${from}/src/ffconf.h conf)
    string(REGEX MATCHALL "#define[ \t]+FF_FS_EXFAT[ \t]+0" off "${conf}")
    list(LENGTH off offs)
    if(NOT offs EQUAL 1)
        message(FATAL_ERROR "tools/fatfs_exfat.cmake: ESP-IDF's ffconf.h doesn't switch exFAT off the way it did "
                            "(FF_FS_EXFAT 0, once). See how this ESP-IDF does it, and change that file to suit")
    endif()
    string(REGEX REPLACE "#define[ \t]+FF_FS_EXFAT[ \t]+0" "#define FF_FS_EXFAT\t\t1" conf "${conf}")
    tropo_write(${to}/fatfs/src/ffconf.h "${conf}")

    # (the pieces of C below are FatFs's own lines, tabs and all: an editor that turns tabs into spaces breaks them)
    file(READ ${from}/src/ff.c ff)
    # 2
    tropo_swap(ff "dir_read" [==[
					res = load_xdir(dp);	/* Load the entry block */
					if (res == FR_OK) {
						dp->obj.attr = fs->dirbuf[XDIR_Attr] & AM_MASK;	/* Get attribute */
					}
					break;
]==] [==[
					res = load_xdir(dp);	/* Load the entry block */
					if (res == FR_OK) {
						dp->obj.attr = fs->dirbuf[XDIR_Attr] & AM_MASK;	/* Get attribute */
						break;
					}
					/* Tropo: a broken entry block (a write cut short) is stepped over. It is not the end of its folder */
					if (res != FR_INT_ERR) break;
					res = dir_sdi(dp, dp->blk_ofs);
					if (res != FR_OK) break;
]==])
    # 3
    tropo_swap(ff "load_xdir, its sum" [==[
		if (xdir_sum(dirb) != ld_word(dirb + XDIR_SetSum)) return FR_INT_ERR;
]==] [==[
		if (xdir_sum(dirb) != ld_word(dirb + XDIR_SetSum) && !tropo_xdir_whole(dp->obj.fs, dirb)) return FR_INT_ERR;
]==])
    tropo_swap(ff "load_xdir" [==[
static FRESULT load_xdir (	/* FR_INT_ERR: invalid entry block */
]==] [==[
/* Tropo: is an entry block whose sum is wrong whole in every other way? (tools/fatfs_exfat.cmake in Tropo Deck says
   when that happens, and why such a block is taken as it is.) The stream entry keeps a sum of the name, which ties it
   to the name entries; there are as many entries as the name needs; and where the file is and how long make sense */
static int tropo_xdir_whole (
	FATFS* fs,			/* Filesystem object */
	const BYTE* dirb	/* The loaded entry block 85+C0+C1s */
)
{
	UINT nc = dirb[XDIR_NumName], di = SZDIRE * 2, n;
	WORD sum = 0;
	WCHAR chr;
	QWORD size = ld_qword(dirb + XDIR_FileSize);
	DWORD clst = ld_dword(dirb + XDIR_FstClus);


	if (nc == 0 || MAXDIRB(nc) != (UINT)(dirb[XDIR_NumSec] + 1) * SZDIRE) return 0;
	for (n = 0; n < nc; n++, di += 2) {
		if ((di % SZDIRE) == 0) di += 2;
		chr = (WCHAR)ff_wtoupper(ld_word(dirb + di));
		if (chr == 0) return 0;
		sum = ((sum & 1) ? 0x8000 : 0) + (sum >> 1) + (chr & 0xFF);
		sum = ((sum & 1) ? 0x8000 : 0) + (sum >> 1) + (chr >> 8);
	}
	if (sum != ld_word(dirb + XDIR_NameHash)) return 0;
	if (ld_qword(dirb + XDIR_ValidFileSize) > size) return 0;
	if (clst == 0) return size == 0;	/* (a file with nothing in it is nowhere) */
	if (clst < 2 || clst >= fs->n_fatent) return 0;
	if ((dirb[XDIR_GenFlags] & 2) && size > (QWORD)(fs->n_fatent - clst) * fs->csize * SS(fs)) return 0;	/* (in one piece: it has to fit) */
	return 1;
}


static FRESULT load_xdir (	/* FR_INT_ERR: invalid entry block */
]==])
    tropo_write(${to}/fatfs/src/ff.c "${ff}")
endfunction()

if(CMAKE_SCRIPT_MODE_FILE AND DEFINED FROM AND DEFINED TO)
    tropo_fatfs(${FROM} ${TO})
endif()
