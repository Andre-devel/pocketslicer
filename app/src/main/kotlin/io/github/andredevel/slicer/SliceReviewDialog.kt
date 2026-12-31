package io.github.andredevel.slicer

import androidx.annotation.StringRes
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import io.github.andredevel.slicer.core.PresetKind
import io.github.andredevel.slicer.ui.components.AppButton
import io.github.andredevel.slicer.ui.components.ButtonStyle
import io.github.andredevel.slicer.ui.components.SelectField

/** Ação de "Fatiar" que antes abre [SliceReviewDialog]; o fatiamento começa na confirmação dele. */
@Composable
internal fun rememberSliceReview(state: SlicerUiState, viewModel: SlicerViewModel): () -> Unit {
    var open by rememberSaveable { mutableStateOf(false) }
    val requestNotifications = rememberNotificationPermission()
    if (open) {
        SliceReviewDialog(state, viewModel, { open = false }) {
            open = false
            requestNotifications()
            viewModel.sliceAfterEdits()
        }
    }
    return { open = true }
}

/**
 * Conferência antes de fatiar: temperaturas, placa, camada, time-lapse e o que mais muda de peça
 * para peça. Cada campo altera o perfil em edição na hora, como na tela Parâmetros.
 */
@Composable
private fun SliceReviewDialog(state: SlicerUiState, viewModel: SlicerViewModel, onDismiss: () -> Unit, onSlice: () -> Unit) {
    val focus = LocalFocusManager.current
    Dialog(onDismissRequest = onDismiss, properties = DialogProperties(usePlatformDefaultWidth = false)) {
        // O foco da janela do diálogo, não o da tela por baixo.
        val dialogFocus = LocalFocusManager.current
        Surface(
            Modifier.padding(16.dp).widthIn(max = 560.dp).imePadding(),
            shape = MaterialTheme.shapes.extraLarge,
            color = MaterialTheme.colorScheme.surface,
        ) {
            Column {
                Column(Modifier.padding(start = 24.dp, end = 24.dp, top = 20.dp, bottom = 12.dp)) {
                    Text(stringResource(R.string.slice_review_title), style = MaterialTheme.typography.titleLarge)
                    Text(
                        listOfNotNull(state.presets[PresetKind.PRINTER]?.selected, state.presets[PresetKind.PROCESS]?.selected).joinToString(" · "),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
                HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)
                Column(
                    Modifier.weight(1f, fill = false).verticalScroll(rememberScrollState()).padding(horizontal = 24.dp, vertical = 12.dp),
                    verticalArrangement = Arrangement.spacedBy(4.dp),
                ) {
                    ReviewFields(state, viewModel)
                }
                HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)
                Row(
                    Modifier.fillMaxWidth().padding(12.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp, Alignment.End),
                ) {
                    AppButton(stringResource(R.string.close), onDismiss, style = ButtonStyle.TEXT)
                    AppButton(
                        stringResource(R.string.slice_plate, state.plateNumber),
                        {
                            // O campo em edição só aplica o valor ao perder o foco.
                            dialogFocus.clearFocus()
                            focus.clearFocus()
                            onSlice()
                        },
                        icon = R.drawable.ic_bolt, enabled = state.canSlice,
                    )
                }
            }
        }
    }
}

@Composable
private fun ReviewFields(state: SlicerUiState, viewModel: SlicerViewModel) {
    val bed = state.bedTypes
    val (bedInitial, bedOther) = bedTemperatureKeys(bed?.current)

    SectionTitle(
        if (state.filaments.size > 1) stringResource(R.string.slice_review_first_filament, state.filaments.first())
        else state.filaments.firstOrNull().orEmpty(),
    )
    ReviewOption(state, viewModel, PresetKind.FILAMENT, "nozzle_temperature_initial_layer", R.string.slice_review_nozzle_initial)
    ReviewOption(state, viewModel, PresetKind.FILAMENT, "nozzle_temperature", R.string.slice_review_nozzle)
    if (bed != null && bed.values.isNotEmpty()) {
        Text(stringResource(R.string.bed_type), style = MaterialTheme.typography.bodySmall)
        SelectField(bed.current, bed.values, viewModel::setBedType, Modifier.fillMaxWidth(), labels = bed.labels, enabled = state.editable)
    }
    ReviewOption(state, viewModel, PresetKind.FILAMENT, bedInitial, R.string.slice_review_bed_initial)
    ReviewOption(state, viewModel, PresetKind.FILAMENT, bedOther, R.string.slice_review_bed)

    SectionTitle(stringResource(R.string.process_parameters))
    // Rótulo do próprio Orca, no idioma do app.
    for (key in PROCESS_KEYS) ReviewOption(state, viewModel, PresetKind.PROCESS, key)
}

@Composable
private fun SectionTitle(text: String) {
    Text(text, style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(top = 8.dp))
}

/** Linha da opção [key], se o motor a tem; [label] troca o nome curto do Orca ("Other layers"). */
@Composable
private fun ReviewOption(state: SlicerUiState, viewModel: SlicerViewModel, kind: PresetKind, key: String, @StringRes label: Int? = null) {
    val def = state.optionDefs[kind]?.find { it.key == key } ?: return
    val values = state.presets[kind]?.values ?: return
    val value = values.values[key] ?: return
    val saved = values.saved[key]?.takeIf { key in values.dirty }
    OptionRow(
        if (label != null) def.copy(label = stringResource(label)) else def,
        value, saved, advanced = false, enabled = state.editable,
        onReset = { saved?.let { viewModel.setOption(kind, key, it) } },
        fallback = values.fallback[key],
        dense = true,
    ) { viewModel.setOption(kind, key, it) }
}

/** Temperaturas de mesa (1ª camada, demais) que valem para o tipo de placa, como no Orca. */
private fun bedTemperatureKeys(bedType: String?): Pair<String, String> {
    val prefix = when (bedType) {
        "Cool Plate" -> "cool_plate"
        "Engineering Plate" -> "eng_plate"
        "Textured PEI Plate" -> "textured_plate"
        "Textured Cool Plate" -> "textured_cool_plate"
        "Supertack Plate" -> "supertack_plate"
        else -> "hot_plate"
    }
    return "${prefix}_temp_initial_layer" to "${prefix}_temp"
}

private val PROCESS_KEYS = listOf(
    "layer_height",
    "timelapse_type",
    "wall_loops",
    "sparse_infill_density",
    "enable_support",
    "brim_type",
)
