/* v151: copia do decodificador MPEG-1 da libdragon com o buffer de leitura do arquivo menor
 * (32 KB em vez de 128 KB). O de 128 KB era o pedido de memoria que falhava depois de varias
 * fases (Out of memory em plm_buffer_create_with_capacity). Na ROM o arquivo e lido direto por
 * DMA, 32 KB sobra (os videos usam ~1 a 3 KB por quadro). Substitui o mpeg1.o da biblioteca. */
#define PLM_BUFFER_DEFAULT_SIZE (32 * 1024)
#include "video/mpeg1.c"   /* da fonte da libdragon (LIBDRAGON_SRC no Makefile) */
