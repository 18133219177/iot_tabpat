package com.example.esp32prov.ui

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.example.esp32prov.control.MemoryEntry

private data class MemorySubmission(
    val id: Long?, val revision: Int, val text: String, val previousIds: Set<Long>
)

@OptIn(ExperimentalMaterial3Api::class)
@Composable
internal fun MemorySheet(
    memories: List<MemoryEntry>,
    conflicts: List<MemoryEntry>,
    status: String,
    busy: Boolean,
    connected: Boolean,
    onDismiss: () -> Unit,
    onRefresh: () -> Unit,
    onSave: (String) -> Unit,
    onUpdate: (Long, Int, String) -> Unit,
    onDelete: (Long, Int) -> Unit,
    onClear: () -> Unit
) {
    val colors = MaterialTheme.colorScheme
    val canWrite = connected && !busy
    var editing by rememberSaveable { mutableStateOf(false) }
    var editId by rememberSaveable { mutableStateOf<Long?>(null) }
    var editRevision by rememberSaveable { mutableStateOf(0) }
    var draft by rememberSaveable { mutableStateOf("") }
    var submitted by remember { mutableStateOf<MemorySubmission?>(null) }
    var deleteEntry by remember { mutableStateOf<MemoryEntry?>(null) }
    var confirmClear by remember { mutableStateOf(false) }
    val duplicate = memories.any { it.text == draft.trim() && it.id != editId }

    // Close only after the gateway's returned list confirms this particular write.
    // A refresh or a failed request never overwrites the editor's draft/revision.
    LaunchedEffect(memories.toList(), submitted, busy) {
        if (busy) return@LaunchedEffect
        val pending = submitted ?: return@LaunchedEffect
        val confirmed = memories.any {
            it.text == pending.text && if (pending.id == null) it.id !in pending.previousIds
            else it.id == pending.id && it.revision > pending.revision
        }
        if (confirmed) {
            editing = false
            draft = ""
            submitted = null
        }
    }

    ModalBottomSheet(
        onDismissRequest = onDismiss,
        containerColor = colors.surface,
        sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)
    ) {
        Column(Modifier.fillMaxWidth().padding(horizontal = 24.dp).padding(bottom = 24.dp)) {
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                Text("长期记忆", fontSize = 22.sp, fontWeight = FontWeight.Medium, modifier = Modifier.weight(1f))
                TextButton(onClick = onRefresh, enabled = connected && !busy) { Text("刷新") }
            }
            Text("只保存你明确要求记住的内容。", color = colors.onSurfaceVariant, fontSize = 13.sp)
            Text("保存在电脑网关；相关记忆会随问题提供给对话模型；App 与桌宠共用。",
                color = colors.onSurfaceVariant, fontSize = 12.sp, lineHeight = 19.sp,
                modifier = Modifier.padding(top = 6.dp))
            if (!connected) Text("连接后管理长期记忆", color = colors.onSurfaceVariant,
                fontSize = 13.sp, modifier = Modifier.padding(top = 12.dp))
            if (status.isNotBlank()) Text(status, fontSize = 12.sp, lineHeight = 18.sp,
                color = colors.onSurfaceVariant, modifier = Modifier.padding(top = 10.dp))
            if (busy) LinearProgressIndicator(Modifier.fillMaxWidth().padding(top = 10.dp))
            Row(Modifier.fillMaxWidth().padding(vertical = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                Text("${memories.size} / 100 条", color = colors.onSurfaceVariant, fontSize = 12.sp,
                    modifier = Modifier.weight(1f))
                TextButton(onClick = { confirmClear = true }, enabled = canWrite && memories.isNotEmpty()) { Text("清空") }
                TextButton(onClick = {
                    editId = null
                    editRevision = 0
                    draft = ""
                    submitted = null
                    editing = true
                }, enabled = canWrite && memories.size < 100) { Text("新增") }
            }
            LazyColumn(Modifier.fillMaxWidth().weight(1f, fill = false),
                verticalArrangement = Arrangement.spacedBy(12.dp)) {
                if (memories.isEmpty()) item {
                    Text(if (busy) "正在读取记忆…" else "这里会显示你明确保存的记忆。",
                        color = colors.onSurfaceVariant, modifier = Modifier.padding(vertical = 24.dp))
                }
                items(memories.take(100), key = { it.id }) { entry ->
                    Surface(shape = MaterialTheme.shapes.medium, color = colors.surfaceVariant) {
                        Column(Modifier.fillMaxWidth().padding(16.dp)) {
                            Text("编号 ${entry.id}", color = colors.onSurfaceVariant, fontSize = 11.sp)
                            Text("更新于 " + java.text.SimpleDateFormat("yyyy-MM-dd HH:mm", java.util.Locale.getDefault()).format(java.util.Date(entry.updatedAt)),
                                color = colors.onSurfaceVariant, fontSize = 11.sp)
                            SelectionContainer {
                                Text(entry.text, fontSize = 15.sp, lineHeight = 23.sp,
                                    modifier = Modifier.padding(top = 8.dp))
                            }
                            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.End) {
                                TextButton(onClick = {
                                    editId = entry.id
                                    editRevision = entry.revision
                                    draft = entry.text
                                    submitted = null
                                    editing = true
                                }, enabled = canWrite) { Text("编辑", fontSize = 12.sp) }
                                TextButton(onClick = { deleteEntry = entry }, enabled = canWrite) { Text("删除", fontSize = 12.sp) }
                            }
                        }
                    }
                }
            }
        }
    }

    if (editing) AlertDialog(
        onDismissRequest = { if (!busy) { editing = false; submitted = null } },
        title = { Text(if (editId == null) "新增记忆" else "编辑记忆 · $editId") },
        text = {
            Column(Modifier.verticalScroll(rememberScrollState()).imePadding()) {
                OutlinedTextField(
                    value = draft,
                    onValueChange = { draft = it.substring(0, it.offsetByCodePoints(0, minOf(300, it.codePointCount(0, it.length)))); submitted = null },
                    label = { Text("希望记住什么？") },
                    supportingText = { Text("${draft.codePointCount(0, draft.length)} / 300") },
                    minLines = 3, maxLines = 7, enabled = !busy,
                    modifier = Modifier.fillMaxWidth()
                )
                if (!connected) Text("连接后才能保存，草稿会保留。", fontSize = 12.sp)
                if (duplicate) Text("已有相同记忆，无需重复保存。", fontSize = 12.sp)
                if (editId == null && submitted != null && !busy) {
                    conflicts.forEach { old ->
                        Text("原记忆 · ${old.id}：${old.text}", fontSize = 13.sp,
                            modifier = Modifier.padding(top = 12.dp))
                        TextButton(enabled = canWrite, onClick = {
                            editId = old.id
                            editRevision = old.revision
                            submitted = null
                        }) { Text("改为更新这条") }
                    }
                }
                if (status.isNotBlank()) Text(status, fontSize = 12.sp,
                    color = colors.onSurfaceVariant, modifier = Modifier.padding(top = 8.dp))
            }
        },
        confirmButton = {
            TextButton(enabled = canWrite && draft.isNotBlank() && !duplicate, onClick = {
                val text = draft.trim()
                submitted = MemorySubmission(editId, editRevision, text, memories.map { it.id }.toSet())
                val id = editId
                if (id == null) onSave(text) else onUpdate(id, editRevision, text)
            }) { Text(if (busy) "等待确认…" else "保存") }
        },
        dismissButton = {
            TextButton(enabled = !busy, onClick = { editing = false; submitted = null }) { Text("取消") }
        }
    )

    deleteEntry?.let { entry ->
        AlertDialog(onDismissRequest = { deleteEntry = null }, title = { Text("删除编号 ${entry.id} 的记忆？") },
            text = { Text("仅移除这条长期记忆，聊天记录保留。删除后无法恢复。") },
            confirmButton = {
                TextButton(enabled = canWrite, onClick = {
                    onDelete(entry.id, entry.revision)
                    deleteEntry = null
                }) { Text("删除") }
            },
            dismissButton = { TextButton(onClick = { deleteEntry = null }) { Text("保留") } })
    }
    if (confirmClear) AlertDialog(onDismissRequest = { confirmClear = false }, title = { Text("清空所有长期记忆？") },
        text = { Text("仅移除所有长期记忆，聊天记录保留。清空后无法恢复。") },
        confirmButton = {
            TextButton(enabled = canWrite && memories.isNotEmpty(), onClick = {
                onClear()
                confirmClear = false
            }) { Text("清空") }
        },
        dismissButton = { TextButton(onClick = { confirmClear = false }) { Text("保留") } })
}
