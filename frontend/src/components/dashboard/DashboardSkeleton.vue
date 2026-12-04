<template>
  <div class="dashboard-skeleton-container">
    <!-- 1. Top Bento Grid Skeletons -->
    <el-row :gutter="16" class="bento-top-row">
      <!-- Left: Hero Net Worth Card Skeleton -->
      <el-col :xs="24" :sm="24" :md="12" class="bento-col">
        <div class="hero-skeleton-card mf-skeleton-card">
          <div class="hero-top">
            <div class="hero-label-wrap">
              <span
                class="mf-skeleton-block"
                style="width: 80px; height: 16px; border-radius: 4px"
              />
              <span class="mf-skeleton-block" style="width: 70px; height: 14px" />
            </div>
            <span
              class="mf-skeleton-block"
              style="width: 65px; height: 22px; border-radius: 12px"
            />
          </div>

          <div class="hero-amount-row">
            <span
              class="mf-skeleton-block"
              style="width: 220px; height: 40px; border-radius: 6px"
            />
            <div class="hero-actions-placeholder">
              <span
                class="mf-skeleton-block"
                style="width: 72px; height: 28px; border-radius: 6px"
              />
              <span
                class="mf-skeleton-block"
                style="width: 60px; height: 28px; border-radius: 6px"
              />
            </div>
          </div>

          <div class="hero-bottom-stats">
            <span class="mf-skeleton-block" style="width: 100%; height: 4px; border-radius: 2px" />
            <div class="hero-bottom-chips">
              <span class="mf-skeleton-block" style="width: 70px; height: 16px" />
              <span class="mf-skeleton-block" style="width: 70px; height: 16px" />
            </div>
          </div>
        </div>
      </el-col>

      <!-- Right: 4 Secondary Cards Skeletons (2x2 Grid) -->
      <el-col :xs="24" :sm="24" :md="12" class="bento-col">
        <div class="secondary-grid">
          <div v-for="i in 4" :key="i" class="secondary-skeleton-card mf-skeleton-card">
            <div class="sec-top">
              <span class="mf-skeleton-block" style="width: 64px; height: 14px" />
              <span
                class="mf-skeleton-block"
                style="width: 26px; height: 26px; border-radius: 6px"
              />
            </div>
            <span class="mf-skeleton-block" style="width: 120px; height: 24px; margin-top: 12px" />
          </div>
        </div>
      </el-col>
    </el-row>

    <!-- 2. Middle Charts Row Skeletons -->
    <el-row :gutter="16" class="charts-row">
      <!-- Net Worth Chart Card Skeleton -->
      <el-col :xs="24" :md="14" :lg="15">
        <div class="chart-skeleton-card mf-skeleton-card">
          <div class="card-header-placeholder">
            <span class="mf-skeleton-block" style="width: 110px; height: 18px" />
            <span
              class="mf-skeleton-block"
              style="width: 130px; height: 18px; border-radius: 6px"
            />
          </div>
          <div class="chart-canvas-placeholder">
            <span
              class="mf-skeleton-block"
              style="width: 100%; height: 290px; border-radius: 8px"
            />
          </div>
        </div>
      </el-col>

      <!-- Asset Allocation Pie Skeleton -->
      <el-col :xs="24" :md="10" :lg="9">
        <div class="chart-skeleton-card mf-skeleton-card">
          <div class="card-header-placeholder">
            <span class="mf-skeleton-block" style="width: 100px; height: 18px" />
            <span
              class="mf-skeleton-block"
              style="width: 90px; height: 22px; border-radius: 999px"
            />
          </div>
          <div class="pie-placeholder-wrap">
            <span class="mf-skeleton-block pie-circle-placeholder" />
          </div>
        </div>
      </el-col>
    </el-row>

    <!-- 3. Bottom Charts Row Skeletons -->
    <el-row :gutter="16" class="charts-row">
      <el-col :xs="24" :md="12">
        <div class="chart-skeleton-card mf-skeleton-card">
          <div class="card-header-placeholder">
            <span class="mf-skeleton-block" style="width: 110px; height: 18px" />
            <span
              class="mf-skeleton-block"
              style="width: 110px; height: 24px; border-radius: 6px"
            />
          </div>
          <div class="chart-canvas-placeholder">
            <span
              class="mf-skeleton-block"
              style="width: 100%; height: 270px; border-radius: 8px"
            />
          </div>
        </div>
      </el-col>

      <el-col :xs="24" :md="12">
        <div class="chart-skeleton-card mf-skeleton-card">
          <div class="card-header-placeholder">
            <span class="mf-skeleton-block" style="width: 110px; height: 18px" />
            <span class="mf-skeleton-block" style="width: 96px; height: 18px" />
          </div>
          <div class="table-rows-placeholder">
            <span
              v-for="r in 6"
              :key="r"
              class="mf-skeleton-block"
              style="width: 100%; height: 34px; border-radius: 6px"
            />
          </div>
        </div>
      </el-col>
    </el-row>
  </div>
</template>

<script setup lang="ts">
// FinTech Glassmorphic Skeleton for Bento Dashboard
</script>

<style scoped>
.dashboard-skeleton-container {
  display: flex;
  flex-direction: column;
  gap: 16px;
}

.bento-top-row,
.charts-row {
  row-gap: 16px;
}

.bento-top-row > .el-col,
.charts-row > .el-col {
  display: flex;
}

.hero-skeleton-card {
  box-sizing: border-box;
  width: 100%;
  height: 100%;
  padding: 24px 26px;
  min-height: 212px;
  border-radius: var(--mf-radius-xl);
  display: flex;
  flex-direction: column;
  justify-content: space-between;
}

.hero-top {
  display: flex;
  justify-content: space-between;
  align-items: center;
}

.hero-label-wrap {
  display: flex;
  align-items: center;
  gap: 10px;
}

.hero-amount-row {
  display: flex;
  justify-content: space-between;
  align-items: center;
  gap: 12px;
}

.hero-actions-placeholder {
  display: flex;
  gap: 8px;
}

.hero-bottom-stats {
  display: flex;
  flex-direction: column;
  gap: 8px;
}

.hero-bottom-chips {
  display: flex;
  gap: 16px;
}

.secondary-grid {
  box-sizing: border-box;
  width: 100%;
  height: 100%;
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 12px;
}

.secondary-skeleton-card {
  box-sizing: border-box;
  padding: 18px 20px;
  border-radius: var(--mf-radius-lg);
  display: flex;
  flex-direction: column;
  justify-content: space-between;
}

.sec-top {
  display: flex;
  justify-content: space-between;
  align-items: center;
}

.chart-skeleton-card {
  box-sizing: border-box;
  width: 100%;
  height: 100%;
  padding: 16px 20px;
  min-height: 340px;
  border-radius: var(--mf-radius-lg);
  display: flex;
  flex-direction: column;
}

.card-header-placeholder {
  display: flex;
  justify-content: space-between;
  align-items: center;
  margin-bottom: 20px;
}

.pie-placeholder-wrap {
  flex: 1;
  display: flex;
  justify-content: center;
  align-items: center;
  min-height: 270px;
}

.pie-circle-placeholder {
  width: 200px;
  height: 200px;
  border-radius: 50%;
}

.table-rows-placeholder {
  display: flex;
  flex-direction: column;
  gap: 12px;
}

@media (max-width: 480px) {
  .secondary-grid {
    grid-template-columns: 1fr;
  }
}
</style>
