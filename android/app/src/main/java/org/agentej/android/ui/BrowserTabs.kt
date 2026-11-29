package org.agentej.android.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.Close
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import org.agentej.android.Util

/** Height of one pane's tab strip; deliberately short so dual pane stays usable. */
private val TabStripHeight = 34.dp
private val TabChipHeight = 28.dp

/**
 * MT-style tab strip for one pane. It is always visible, even with one tab:
 * that is where the "+" lives, so tabs stay discoverable without adding another
 * top-bar action that would only work for the active pane. The strip is kept to
 * 34dp, and a single tab merely looks like a small path label above the listing.
 */
@Composable
fun PaneTabs(
    pane: Pane,
    paneActive: Boolean,
    onSelect: (Int) -> Unit,
    onNew: () -> Unit,
    onClose: (Int) -> Unit,
    modifier: Modifier = Modifier
) {
    val scroll = rememberLazyListState()
    LaunchedEffect(pane.active, pane.tabs.size) {
        if (pane.tabs.isNotEmpty()) {
            scroll.animateScrollToItem(pane.active.coerceAtMost(pane.tabs.lastIndex))
        }
    }
    val bg = if (paneActive) MaterialTheme.colorScheme.background else Ej.colors.paneIdle
    Column(modifier.fillMaxWidth()) {
        LazyRow(
            Modifier.fillMaxWidth().height(TabStripHeight).background(bg),
            state = scroll,
            contentPadding = PaddingValues(horizontal = 4.dp),
            horizontalArrangement = Arrangement.spacedBy(4.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            itemsIndexed(pane.tabs, key = { _, tab -> tab.id }) { index, tab ->
                PaneTabChip(
                    tab = tab,
                    selected = index == pane.active,
                    closable = pane.tabs.size > 1,
                    onSelect = { onSelect(index) },
                    onClose = { onClose(index) }
                )
            }
            item(key = "new-tab") {
                Box(
                    Modifier.size(28.dp).clip(CircleShape)
                        .clickable(role = Role.Button, onClickLabel = "New tab", onClick = onNew),
                    contentAlignment = Alignment.Center
                ) {
                    Icon(
                        Icons.Default.Add,
                        contentDescription = "New tab",
                        tint = MaterialTheme.colorScheme.primary,
                        modifier = Modifier.size(16.dp)
                    )
                }
            }
        }
        HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)
    }
}

@Composable
private fun PaneTabChip(
    tab: PaneTab,
    selected: Boolean,
    closable: Boolean,
    onSelect: () -> Unit,
    onClose: () -> Unit
) {
    val label = tabLabel(tab)
    val fg = if (selected) MaterialTheme.colorScheme.onPrimaryContainer
    else MaterialTheme.colorScheme.onSurfaceVariant
    Row(
        Modifier.height(TabChipHeight)
            .widthIn(max = 168.dp)
            .clip(RoundedCornerShape(6.dp))
            .background(if (selected) MaterialTheme.colorScheme.primaryContainer else Color.Transparent)
            .clickable(role = Role.Tab, onClickLabel = "Open ${tab.path}", onClick = onSelect)
            .padding(start = 9.dp, end = if (closable) 2.dp else 9.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        Text(
            label,
            fontSize = 11.sp,
            lineHeight = 12.sp,
            fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Normal,
            color = fg,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f, fill = false)
        )
        if (closable) {
            Box(
                Modifier.size(24.dp).clip(CircleShape)
                    .clickable(role = Role.Button, onClickLabel = "Close $label tab", onClick = onClose),
                contentAlignment = Alignment.Center
            ) {
                Icon(
                    Icons.Default.Close,
                    contentDescription = "Close $label tab",
                    tint = fg,
                    modifier = Modifier.size(13.dp)
                )
            }
        }
    }
}

/** Short tab caption: the folder name, prefixed by the archive when browsing inside one. */
internal fun tabLabel(tab: PaneTab): String {
    val split = Util.splitArchive(tab.path)
    if (split == null) return Util.title(tab.path)
    val archive = split.first.substringAfterLast('/')
    val inner = split.second.trimEnd('/')
    return if (inner.isEmpty()) archive else "$archive/$inner"
}
