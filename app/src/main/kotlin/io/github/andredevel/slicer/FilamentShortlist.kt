package io.github.andredevel.slicer

/**
 * Enxuga a lista de filamentos para um perfil por marca e material: "Bambu PLA Basic", e não as
 * quinze variantes de PLA da Bambu. Os de [keep] (os do usuário e os em uso) ficam sempre.
 * Marca e material saem do nome, que é o que o motor informa.
 */
internal fun shortlistFilaments(names: List<String>, keep: Set<String>): List<String> {
    val best = HashMap<String, String>()
    val unknown = HashSet<String>()
    for (name in names) {
        val short = name.substringBefore(" @")
        val brand = brandOf(short)
        val material = MATERIAL.find(short)?.value?.uppercase()
        if (material == null) {
            // Sem material no nome: os especiais da Creality ("CR-Silk", "Hyper Marble") são PLA.
            if (brand != "Creality") unknown += name
            continue
        }
        val key = "$brand|$material|${"Support" in short}"
        val current = best[key]
        if (current == null || rank(name) < rank(current)) best[key] = name
    }
    val chosen = best.values.toHashSet()
    return names.filter { it in chosen || it in unknown || it in keep }
}

/** Quanto menor, mais "o padrão" da marca: Basic, o de nome simples, Hyper (Creality), o mais curto. */
private fun rank(name: String): Int {
    val short = name.substringBefore(" @")
    val words = short.split(' ')
    val tier = when {
        "Basic" in words -> 0
        words.size == 2 && MATERIAL.matches(words[1]) -> 1
        words.first() == "Hyper" && words.size == 2 -> 2
        "95A" in words && words.size <= 3 -> 3
        else -> 4
    }
    return tier * 1000 + short.length
}

/** A Creality e a Polymaker vendem linhas com nome próprio. */
private fun brandOf(short: String): String {
    val first = short.substringBefore(' ')
    return when {
        CREALITY_LINES.any { short.startsWith(it, ignoreCase = true) } -> "Creality"
        first.startsWith("Poly") -> "Polymaker"
        else -> first
    }
}

private val CREALITY_LINES = listOf("Creality", "CR-", "Hyper ", "Ender", "EN-", "HP-")

/** Material com o reforço (PETG-CF é outro material que PETG); os mais longos primeiro. */
private val MATERIAL = Regex("(?<![A-Za-z])(PAHT|PA6|PA12|PA|PETG|PET|PCTG|PC|PLA|ABS|ASA|TPU|TPE|PVA|BVOH|HIPS|PPA|PPS|PP|PE|PHA|EVA)(-(CF|GF)\\d*)?(?![A-Za-z])")
