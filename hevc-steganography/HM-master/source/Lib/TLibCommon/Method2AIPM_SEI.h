/** \file     Method2AIPM_SEI.h
    \brief    Doplòková zpráva ve videu pro metodu 2A


    Dekodér ète zprávu z dekódovaných intra režimù
    Potøebuje vìdìt, kolik bitù oficiální STC do každého kanálu vložila a jak se délka rozdìlila do dvou LSB vrstev
*/

#ifndef __METHOD2AIPM_SEI__
#define __METHOD2AIPM_SEI__

#include "SEI.h"

#include <cstdint>
#include <vector>

//! \ingroup TLibCommon
//! \{



// Data, která metoda 2A pøipojí ke snímku, aby dekodér zprávu pøeèetl stejnì
struct CoverIPM_SEI
{
    static const UChar UUID[16];            ///< Unikátní identifikátor
    static const UInt   MAGIC = 0x324D5049u;  ///< Bajty dají text IPM2 - kontrola typu payloadu (taková znaèka)
    static const UInt   VERSION = 2;         ///< Verze projektu. Jiná verze se odmítne, aby se data nepøeèetla špatnì
    UInt payload_bits_per_ch[3];   ///< Kolik bitù zprávy šlo do jednotlivých kanálù 1, 2 a 3
    UInt layer1_bits_per_ch[3];             ///< Kolik z nich je ve 2. LSB vrstvì (L1). L0 = payload - L1


    CoverIPM_SEI()
    {
        payload_bits_per_ch[0] = payload_bits_per_ch[1] = payload_bits_per_ch[2] = 0;
        layer1_bits_per_ch[0] = layer1_bits_per_ch[1] = layer1_bits_per_ch[2] = 0;
    }

    /// Serializace do posloupnosti bajtù, která se vloží do SEI 
    Void serialize(std::vector<UChar>& out) const;

    /// Deserializace - pøeète bajty zpìt
    static Bool deserialize(const std::vector<UChar>& data, CoverIPM_SEI& out);

    /// Mezi SEI zprávami snímku najde tu s naším UUID a pøeète ji
    static Bool parseFromSEIMessages(SEIMessages& seiMessages, CoverIPM_SEI& out);

    /// Vytvoøí SEI objekt, který HM vloží do videa
    SEIUserDataUnregistered* createUserDataSEI() const;
};


//! \}

#endif // __METHOD2AIPM_SEI__
