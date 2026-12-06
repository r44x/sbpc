/* What the PCUP overlay host needs from the sound output. SBPC's volumes are its own settings
   (audio_master, audio_music, audio_sfx), applied by play.c, so this is only the host's built-in
   "audio_volume" key, which SBPC doesn't use. */
#ifndef SBPC_PLATFORM_SOUND_H
#define SBPC_PLATFORM_SOUND_H

void sound_set_volume(float v);

#endif
