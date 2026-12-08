/* visual port 12-07 unit removals: ADD_VARIABLE lines only, appended inside n_variables::impl_t */
ADD_VARIABLE( bool, m_remove_zoom_first, false );
ADD_VARIABLE( bool, m_remove_zoom_second, false );
ADD_VARIABLE( bool, m_scoped_fov_override, false );
ADD_VARIABLE( float, m_scoped_fov, 40.f );
ADD_VARIABLE( bool, m_remove_particles, false );
ADD_VARIABLE( bool, m_remove_world, false );
ADD_VARIABLE( bool, m_remove_players, false );
ADD_VARIABLE( bool, m_remove_viewmodel, false );
ADD_VARIABLE_VECTOR( bool, 2, m_overhead_remove, false );
ADD_VARIABLE( bool, m_remove_team_intro, false );
ADD_VARIABLE( bool, m_remove_view_shake, false );
ADD_VARIABLE( bool, m_viewmodel_steady, false );
ADD_VARIABLE( float, m_viewmodel_pitch, 0.f );
ADD_VARIABLE( float, m_viewmodel_yaw, 0.f );
ADD_VARIABLE( float, m_third_person_hull, 9.f );
ADD_VARIABLE( bool, m_local_alpha, false );
ADD_VARIABLE( float, m_local_alpha_opacity, 0.5f );
ADD_VARIABLE( bool, m_local_alpha_only_scoped, true );
