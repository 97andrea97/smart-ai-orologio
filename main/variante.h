// Variante dell'orologio (23/12/2026), scelta in compilazione dal CMakeLists.txt di cima:
// VARIANTE_OROLOGIO=V nell'ambiente definisce OROLOGIO_V, se no si compila la A di sempre.
// A: l'orologio completo di Andrea. V: il secondo orologio, solo per parlare a voce con Vido (dispositivo "vido" sul PC):
// niente approvazioni, liste, sezioni dell'assistente, Mimichat, ne' sblocco con la frase.
// Nel codice VARIANTE_V si usa dentro if (VARIANTE_V) e non con #if, cosi' le funzioni della A restano usate e
// -Werror=unused-function non scatta.
#pragma once

#if defined(OROLOGIO_V) && OROLOGIO_V
#define VARIANTE_V 1
#define VARIANTE_LETTERA "V"
#else
#define VARIANTE_V 0
#define VARIANTE_LETTERA "A"
#endif
