/**
 **************************************************************************************************
 *@file               :   board_ota_public_key.h
 *@brief              :   Ed25519 verification key for firmware upgrades.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef BOARD_OTA_PUBLIC_KEY_H
#define BOARD_OTA_PUBLIC_KEY_H

/* includes -------------------------------------------------------------------------------------*/
#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* Release Ed25519 public key. Keep its signing key outside the repository. */
#define BOARD_OTA_PUBLIC_KEY_BYTES                                                          \
    {0xAFU, 0x70U, 0x75U, 0x14U, 0xCCU, 0xC8U, 0x8BU, 0xCAU,  \
     0x08U, 0x45U, 0x05U, 0x3BU, 0x4EU, 0x98U, 0xEFU, 0x5AU,  \
     0xC4U, 0x0AU, 0xCBU, 0x8DU, 0x30U, 0xDBU, 0xD9U, 0xABU,  \
     0x47U, 0xC0U, 0x93U, 0xE1U, 0x18U, 0x10U, 0xF0U, 0x5CU}

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* BOARD_OTA_PUBLIC_KEY_H */
/* end of file ----------------------------------------------------------------------------------*/
