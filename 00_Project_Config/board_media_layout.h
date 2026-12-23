/**
 **************************************************************************************************
 *@file               :   board_media_layout.h
 *@brief              :   Name the import and upgrade paths shared by TF cards and USB drives.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef BOARD_MEDIA_LAYOUT_H
#define BOARD_MEDIA_LAYOUT_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* Keep names as single ASCII path components, without slashes. */
#define BOARD_MEDIA_CFG_DIRECTORY     "0-cfg"
#define BOARD_MEDIA_MP3_DIRECTORY     "1-mp3"
#define BOARD_MEDIA_UPGRADE_DIRECTORY "2-upgrade"

#define BOARD_MEDIA_CFG_FILENAME         "checkpoint.cfg"
#define BOARD_MEDIA_MP3_DELETE_FILENAME  "MP3DEL.TXT"
#define BOARD_MEDIA_UPGRADE_FILENAME     "UPDATE.BIN"

#define BOARD_MEDIA_CFG_PATH "/" BOARD_MEDIA_CFG_DIRECTORY "/" BOARD_MEDIA_CFG_FILENAME
#define BOARD_MEDIA_MP3_PATH "/" BOARD_MEDIA_MP3_DIRECTORY
#define BOARD_MEDIA_MP3_DELETE_PATH BOARD_MEDIA_MP3_PATH "/" BOARD_MEDIA_MP3_DELETE_FILENAME
#define BOARD_MEDIA_UPGRADE_PATH "/" BOARD_MEDIA_UPGRADE_DIRECTORY "/" BOARD_MEDIA_UPGRADE_FILENAME

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* BOARD_MEDIA_LAYOUT_H */
/* end of file ----------------------------------------------------------------------------------*/
