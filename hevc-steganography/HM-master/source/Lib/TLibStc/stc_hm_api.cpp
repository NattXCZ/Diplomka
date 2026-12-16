/** \file     stc_hm_api.cpp
    \brief    Implementace C++ wrapper funkcí nad knihovnou STC z Binghamton University
*/

#include "stc_hm_api.h"

#include "stc_embed_c.h"
#include "stc_extract_c.h"
#include "stc_ml_c.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace stc_ref
{

    namespace
    {
        /// Ovìøí, zda je cena zmìny koneèná (tj. daná úprava není zakázaná)
        bool isFiniteCost(float c)
        {
            return c < F_INF;
        }

        //Záložní vkládání pro pøípad, kdy je poèet bitù zprávy menší než poèet nosièù (m < n)
        Pm1EmbedResult pm1_embed_leftover_lsb(const std::vector<int>& cover,
            const std::vector<float>& costs3,
            const std::vector<uint8_t>& message,
            uint32_t height)
        {
            Pm1EmbedResult out;
            out.ok = false;
            out.num_msg_bits[0] = 0;
            out.num_msg_bits[1] = 0;
            out.embedded_bits = 0;
            out.distortion = 0.f;
            out.stego = cover;

            const std::size_t n = cover.size();
            std::vector<uint8_t> coverBits(n, 0);
            std::vector<double> bitCosts(n, 0.0);
            const double inf = std::numeric_limits<double>::infinity();

            // Pøevod trojic cen [-1, 0, +1]: cena zmìny LSB je minimum z cen posunu o -1 a +1
            for (std::size_t i = 0; i < n; i++)
            {
                coverBits[i] = static_cast<uint8_t>(cover[i] & 1);
                const float cm = costs3[3 * i + 0];
                const float cp = costs3[3 * i + 2];
                double flip = inf;
                if (isFiniteCost(cm))
                {
                    flip = std::min(flip, static_cast<double>(cm));
                }
                if (isFiniteCost(cp))
                {
                    flip = std::min(flip, static_cast<double>(cp));
                }
                bitCosts[i] = flip;
            }

            // Spuštìní binárního STC nad extrahovanými LSB bity
            const BinaryEmbedResult bin = binary_embed(coverBits, bitCosts, message, height);
            if (!bin.ok || bin.stego.size() != n)
            {
                fprintf(stderr, "stc_ref::pm1_embed: leftover binary STC failed\n");
                return out;
            }

            // Promítnutí požadovaných zmìn LSB zpìt do celoèíselných hodnot výbìrem levnìjšího smìru (-1 / +1)
            out.stego = cover;
            float dist = 0.f;
            for (std::size_t i = 0; i < n; i++)
            {
                if ((bin.stego[i] & 1u) == coverBits[i])
                {
                    continue;
                }
                const float cm = costs3[3 * i + 0];
                const float cp = costs3[3 * i + 2];
                const bool minusOk = isFiniteCost(cm);
                const bool plusOk = isFiniteCost(cp);
                if (minusOk && (!plusOk || cm <= cp))
                {
                    out.stego[i] = cover[i] - 1;
                    dist += cm;
                }
                else if (plusOk)
                {
                    out.stego[i] = cover[i] + 1;
                    dist += cp;
                }
            }

            out.num_msg_bits[0] = static_cast<uint32_t>(message.size());
            out.num_msg_bits[1] = 0;
            out.embedded_bits = out.num_msg_bits[0];
            out.distortion = dist;
            out.ok = true;
            fprintf(stderr,
                "stc_ref::pm1_embed: leftover m=%zu n=%zu uses binary LSB STC (official ML-STC unchanged)\n",
                message.size(), n);
            return out;
        }

        /// Rozpozná, zda byl pøi vkládání použit záložní binární režim LSB (druhá vrstva má 0 bitù a m < n)
        bool useLeftoverLsbExtract(const std::vector<int>& stego, const uint32_t num_msg_bits[2])
        {
            const uint32_t total = num_msg_bits[0] + num_msg_bits[1];
            return num_msg_bits[1] == 0 && total > 0 && total < static_cast<uint32_t>(stego.size());
        }

    } // namespace

    Pm1EmbedResult pm1_embed(const std::vector<int>& cover,
        const std::vector<float>& costs3,
        const std::vector<uint8_t>& message,
        uint32_t height)
    {
        Pm1EmbedResult out;
        out.ok = false;
        out.num_msg_bits[0] = 0;
        out.num_msg_bits[1] = 0;
        out.embedded_bits = 0;
        out.distortion = 0.f;
        out.stego = cover;

        const uint n = (uint)cover.size();

        // Prázdný vstup nevyžaduje žádné zmìny
        if (n == 0 || message.empty())
        {
            out.ok = true;
            return out;
        }

        // Kontrola konzistence velikosti pole cen (musí obsahovat 3 hodnoty pro každý prvek)
        if (costs3.size() != 3u * n)
        {
            fprintf(stderr, "stc_ref::pm1_embed: cost array size mismatch\n");
            return out;
        }

        // Pro zprávy kratší než poèet nosièù použijeme bezpeèný binární LSB režim
        if (message.size() < n)
        {
            return pm1_embed_leftover_lsb(cover, costs3, message, height);
        }

        // Pøíprava pracovních kopií polí
        std::vector<int> coverCopy(cover.begin(), cover.end());
        std::vector<float> costsCopy(costs3.begin(), costs3.end());
        std::vector<u8> msgCopy(message.begin(), message.end());

        uint trials = DEFAULT_TRIALS;
        uint num_msg_bits[2] = { 0, 0 };
        try
        {
            out.distortion = stc_pm1_pls_embed(n,
                coverCopy.data(),
                costsCopy.data(),
                (uint)message.size(),
                msgCopy.data(),
                height,
                F_INF,
                out.stego.data(),
                num_msg_bits,
                trials,
                0);
            out.num_msg_bits[0] = num_msg_bits[0];
            out.num_msg_bits[1] = num_msg_bits[1];
            out.embedded_bits = num_msg_bits[0] + num_msg_bits[1];
            out.ok = true;
        }
        catch (const stc_exception& e)
        {
            fprintf(stderr, "stc_ref::pm1_embed failed: %s (id=%u)\n", e.what(), e.error_id);
            out.stego = cover;
            out.ok = false;
        }
        return out;
    }

    std::vector<uint8_t> ml_extract(const std::vector<int>& stego,
        const uint32_t num_msg_bits[2],
        uint32_t height)
    {
        const uint32_t total = num_msg_bits[0] + num_msg_bits[1];
        std::vector<uint8_t> message(total, 0);
        if (stego.empty() || total == 0)
        {
            return message;
        }

        // Pokud byla zpráva vložena v záložním LSB režimu, extrahujeme ji binárním STC z LSB bitù
        if (useLeftoverLsbExtract(stego, num_msg_bits))
        {
            std::vector<uint8_t> lsb(stego.size(), 0);
            for (std::size_t i = 0; i < stego.size(); i++)
            {
                lsb[i] = static_cast<uint8_t>(stego[i] & 1);
            }
            return binary_extract(lsb, total, height);
        }

        // Standardní vícevrstvá extrakce pomocí funkce knihovny STC
        std::vector<int> stegoCopy(stego.begin(), stego.end());
        uint bits[2] = { num_msg_bits[0], num_msg_bits[1] };
        stc_ml_extract((uint)stegoCopy.size(),
            stegoCopy.data(),
            2,
            bits,
            height,
            message.data());
        return message;
    }

    BinaryEmbedResult binary_embed(const std::vector<uint8_t>& cover,
        const std::vector<double>& costs,
        const std::vector<uint8_t>& message,
        uint32_t height)
    {
        BinaryEmbedResult out;
        out.ok = false;
        out.distortion = 0.0;
        out.stego = cover;

        const std::size_t n = cover.size();
        if (n == 0 || message.empty())
        {
            out.ok = true;
            return out;
        }
        if (costs.size() != n)
        {
            fprintf(stderr, "stc_ref::binary_embed: cost array size mismatch\n");
            return out;
        }
        if (message.size() > n)
        {
            fprintf(stderr, "stc_ref::binary_embed: message longer than cover\n");
            return out;
        }

        // Úprava výšky møížky pro velmi krátké zprávy
        const uint32_t hEff = effective_binary_height(message.size(), height);

        std::vector<u8> coverCopy(cover.begin(), cover.end());
        std::vector<u8> msgCopy(message.begin(), message.end());
        std::vector<double> costsCopy(costs.begin(), costs.end());
        std::vector<u8> stegoCopy(n, 0);

        try
        {
            // Výpoèet optimálního stego vektoru
            const double dist = stc_embed(coverCopy.data(),
                (int)n,
                msgCopy.data(),
                (int)msgCopy.size(),
                costsCopy.data(),
                true,
                stegoCopy.data(),
                (int)hEff);
            if (dist < 0.0)
            {
                fprintf(stderr, "stc_ref::binary_embed failed: stc_embed returned -1\n");
                out.stego = cover;
                out.ok = false;
                return out;
            }
            out.distortion = dist;
            out.stego.assign(stegoCopy.begin(), stegoCopy.end());
            out.ok = true;
        }
        catch (const stc_exception& e)
        {
            fprintf(stderr, "stc_ref::binary_embed failed: %s (id=%u)\n", e.what(), e.error_id);
            out.stego = cover;
            out.ok = false;
        }
        return out;
    }

    std::vector<uint8_t> binary_extract(const std::vector<uint8_t>& stego,
        std::size_t messageLength,
        uint32_t height)
    {
        std::vector<uint8_t> message;
        if (stego.empty() || messageLength == 0)
        {
            return message;
        }
        if (messageLength > stego.size())
        {
            fprintf(stderr, "stc_ref::binary_extract: message longer than stego\n");
            return message;
        }

        // Musí použít shodnou efektivní výšku møížky jako pøi vkládání
        const uint32_t hEff = effective_binary_height(messageLength, height);

        message.assign(messageLength, 0);
        std::vector<u8> stegoCopy(stego.begin(), stego.end());
        const int rc = stc_extract(stegoCopy.data(),
            (int)stegoCopy.size(),
            message.data(),
            (int)messageLength,
            (int)hEff);
        if (rc != 0)
        {
            fprintf(stderr, "stc_ref::binary_extract failed (rc=%d)\n", rc);
            message.clear();
        }
        return message;
    }

} // namespace stc_ref
